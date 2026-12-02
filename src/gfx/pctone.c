/* Linear light and the tone curve (gfx/pctone.h). */
#include "gfx/pctone.h"

#include <string.h>

#include "gfx/gl.h"
#include "gfx/packet.h"

static float tone[4];

void nw_pctone_frame(const NwPacket *p)
{
    if (p->pcworld.on) {
        memcpy(tone, p->pcworld.tone, sizeof(tone));
    } else {
        memset(tone, 0, sizeof(tone));
    }
}

void nw_pctone_locate(unsigned program, NwPcToneLocations *loc)
{
    loc->tone = glGetUniformLocation(program, "u_tone");
}

void nw_pctone_bind(const NwPcToneLocations *loc)
{
    glUniform4fv(loc->tone, 1, tone);
}
