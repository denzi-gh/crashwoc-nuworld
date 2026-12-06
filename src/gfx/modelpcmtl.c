#include "gfx/modelpcmtl.h"

#include <string.h>

void nw_modelpcmtl_draw(const NwPcMtl *m, NwPcMtlDraw *d)
{
    /* The draw's colour by its alpha over the frame; added to it; taken from it. */
    static const NwMtlBlend blends[4] = {
        { NW_BLEND_ADD, NW_BLEND_ONE, NW_BLEND_ZERO, false },
        { NW_BLEND_ADD, NW_BLEND_SRC_ALPHA, NW_BLEND_ONE_MINUS_SRC_ALPHA, false },
        { NW_BLEND_ADD, NW_BLEND_SRC_ALPHA, NW_BLEND_ONE, false },
        { NW_BLEND_REVERSE_SUBTRACT, NW_BLEND_SRC_ALPHA, NW_BLEND_ONE, false },
    };
    memset(d, 0, sizeof(*d));
    d->blended = m->alpha != NW_PCMTL_OPAQUE;
    d->blend = blends[m->alpha & 3];
    d->fog = nw_mtl_fog_kind(d->blended, &d->blend);
    d->depth = 2;
    d->tested = m->test != NW_PCMTL_TEST_NONE;
    d->compare = d->tested ? 5 : 1;
    int threshold = (int)(m->cutoff * 128.0f + 0.5f);
    d->threshold = d->tested ? (threshold < 0 ? 0 : threshold > 255 ? 255 : threshold) : 0;
    d->linear = m->filter != 0;
    d->mips = m->mip != 0;
    d->wrap[0] = m->wrap[0];
    d->wrap[1] = m->wrap[1];
    /* Colour, alpha and depth where the alpha passes. Under the threshold a mask leaves nothing; a depth cutoff
       leaves the colour, without the depth: a soft edge that hides nothing behind it. */
    d->pass[0] = (NwMtlPass){ false, true, true, true, false };
    d->passes = 1;
    if (m->test == NW_PCMTL_TEST_DEPTH_CUTOFF) {
        d->pass[1] = (NwMtlPass){ true, true, false, false, false };
        d->passes = 2;
    } else if (m->test == NW_PCMTL_TEST_NEVER) {
        d->passes = 0;
    }
}

bool nw_modelpcmtl_legacy(const NwMtlState *s, NwPcMtlDraw *d)
{
    memset(d, 0, sizeof(*d));
    d->blended = s->abe;
    if (s->abe && !nw_mtl_blend(s->alpha, &d->blend)) {
        return false;
    }
    d->fog = nw_mtl_fog_kind(s->abe, &d->blend);
    d->depth = s->ztst & 3;
    d->tested = s->ate;
    d->compare = s->ate ? s->atst : 1;
    d->threshold = s->aref;
    d->linear = s->mmag == 1;
    d->mips = s->mmin >= 2;
    d->wrap[0] = s->wms == 1 ? NW_PCMTL_CLAMP : NW_PCMTL_REPEAT;
    d->wrap[1] = s->wmt == 1 ? NW_PCMTL_CLAMP : NW_PCMTL_REPEAT;
    d->passes = nw_mtl_passes(s, d->pass);
    return true;
}
