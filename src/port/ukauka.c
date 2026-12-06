/* Uka Uka's models (port/ukauka.h). */
#include "port/ukauka.h"

#include <SDL3/SDL.h>

#include "gfx/packet.h"
#include "nu3d/nugobj.h"
#include "nu3d/nuhgobj.h"
#include "nu3d/numtl.h"
#include "platform/log.h"

/* His models by file name, and the material of the halo in each: the intro's, the two endings' and the bosses'
   (chars\b\ukauka) share a name and a slot, his hologram has one material less. */
static const struct {
    const char *file;
    int halo;
} nw_ukauka_models[] = {
    { "csuka.ghg", 11 },
    { "ukauka.ghg", 11 },
    { "ukaholo.ghg", 10 },
};

/* The mask's joint: the halo is weighted to it alone, so its bind space is where the aura stands. */
static const char nw_ukauka_mask[] = "face";

static const char *nw_ukauka_basename(const char *file)
{
    const char *name = file;
    for (const char *c = file; *c; c++) {
        if (*c == '\\' || *c == '/' || *c == ':') {
            name = c + 1;
        }
    }
    return name;
}

/* The halo's material slot in the model read from `file`, -1 when it is not one of his. */
static int nw_ukauka_halo(const char *file)
{
    const char *name = file ? nw_ukauka_basename(file) : "";
    for (size_t i = 0; i < SDL_arraysize(nw_ukauka_models); i++) {
        if (SDL_strcasecmp(name, nw_ukauka_models[i].file) == 0) {
            return nw_ukauka_models[i].halo;
        }
    }
    return -1;
}

static int nw_ukauka_joint(const struct NUHGOBJ_s *hobj, const char *name)
{
    for (int j = 0; hobj->joints && j < hobj->num_joints; j++) {
        if (hobj->joints[j].name && SDL_strcasecmp(hobj->joints[j].name, name) == 0) {
            return j;
        }
    }
    return -1;
}

/* Marks the skins of the chain that draw under `halo`; returns how many. */
static int nw_ukauka_mark(struct nugobj_s *chain, const struct numtl_s *halo, NwGpuAura aura)
{
    int marked = 0;
    for (struct nugobj_s *gobj = chain; gobj; gobj = gobj->next_gobj) {
        for (struct nugeom_s *geom = gobj->geom; geom; geom = geom->next) {
            if (geom->mtl == halo && geom->skindma) {
                ((NwGpuSkin *)geom->skindma)->aura = aura;
                marked++;
            }
        }
    }
    return marked;
}

void nw_ukauka_model(struct NUHGOBJ_s *hobj, const char *file)
{
    int slot = nw_ukauka_halo(file);
    if (slot < 0 || !hobj) {
        return;
    }
    int joint = nw_ukauka_joint(hobj, nw_ukauka_mask);
    const struct numtl_s *halo = slot < hobj->nummtl ? hobj->mtls[slot] : NULL;
    /* A model under one of his names that is not laid out as his (another build's, a mod's) keeps all its pieces:
       the halo is a blended material, drawn by a skin on the mask's joint. */
    int marked = 0;
    if (joint >= 0 && halo && halo->attrib.alpha != 0) {
        NwGpuAura aura = { .on = true, .joint = (uint8_t)joint };
        for (int i = 0; hobj->layers && i < hobj->num_layers; i++) {
            marked += nw_ukauka_mark(hobj->layers[i].skin_gobj, halo, aura);
            marked += nw_ukauka_mark(hobj->layers[i].blend_skin_gobj, halo, aura);
        }
    }
    if (marked) {
        nw_log_info(NW_LOG_LOAD, "ukauka: %s: the halo (material %d, %d piece%s on joint %d) is drawn as his aura", file,
                    slot, marked, marked == 1 ? "" : "s", joint);
    } else {
        nw_log_warn(NW_LOG_LOAD, "ukauka: %s: no halo where his models have it (material %d on \"%s\"); drawn as it is",
                    file, slot, nw_ukauka_mask);
    }
}
