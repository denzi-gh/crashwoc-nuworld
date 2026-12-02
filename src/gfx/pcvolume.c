/* The irradiance volume on the render thread (gfx/pcvolume.h): four RGBA16F 3D textures, uploaded when a new volume
   is handed over. */
#include "gfx/pcvolume.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/packet.h"
#include "gfx/pcvolume_internal.h"

enum { UNIT_FIRST = 7 };

#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif

static struct {
    GLuint tex[4];
    uint32_t serial; /* the volume in the textures, 0 none */
    NwPcVolume volume;
    bool active;
} pv;

static void upload(const NwPcVolumeData *d)
{
    const NwPcVolume *v = &d->volume;
    size_t count = (size_t)v->n[0] * v->n[1] * v->n[2];
    if (!pv.tex[0]) {
        glGenTextures(4, pv.tex);
    }
    for (int k = 0; k < 4; k++) {
        glActiveTexture(GL_TEXTURE0 + UNIT_FIRST + k);
        glBindTexture(GL_TEXTURE_3D, pv.tex[k]);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, (GLsizei)v->n[0], (GLsizei)v->n[1], (GLsizei)v->n[2], 0, GL_RGBA,
                     GL_FLOAT, d->planes + (size_t)k * count * 4);
    }
    glActiveTexture(GL_TEXTURE0);
    pv.volume = *v;
    pv.serial = v->serial;
}

void nw_pcvolume_frame(const NwPacket *p)
{
    NwPcVolumeData *d = nw_pcvolume_take();
    if (d) {
        upload(d);
        SDL_free(d);
    }
    const NwPcWorld *w = &p->pcworld;
    bool converted = p->pcvolume.flags & NW_PCVOLUME_CONVERTED;
    pv.active = w->on && p->pcvolume.serial != 0 && p->pcvolume.serial == pv.serial &&
                (w->indirect == 2 || (w->indirect == 1 && !converted));
}

bool nw_pcvolume_active(void)
{
    return pv.active;
}

void nw_pcvolume_locate(unsigned program, NwPcVolumeLocations *loc)
{
    static const char *const names[4] = { "u_volume0", "u_volume1", "u_volume2", "u_volume3" };
    for (int k = 0; k < 4; k++) {
        loc->probe[k] = glGetUniformLocation(program, names[k]);
    }
    loc->grid = glGetUniformLocation(program, "u_volume_grid");
    loc->size = glGetUniformLocation(program, "u_volume_size");
}

void nw_pcvolume_bind(const NwPcVolumeLocations *loc)
{
    for (int k = 0; k < 4; k++) {
        glActiveTexture(GL_TEXTURE0 + UNIT_FIRST + k);
        glBindTexture(GL_TEXTURE_3D, pv.active ? pv.tex[k] : 0);
        glUniform1i(loc->probe[k], UNIT_FIRST + k);
    }
    glActiveTexture(GL_TEXTURE0);
    if (!pv.active) {
        glUniform4f(loc->size, 1.0f, 1.0f, 1.0f, 0.0f);
        return;
    }
    const NwPcVolume *v = &pv.volume;
    glUniform4f(loc->grid, v->origin[0], v->origin[1], v->origin[2], 1.0f / v->cell);
    glUniform4f(loc->size, (float)v->n[0], (float)v->n[1], (float)v->n[2], 1.0f);
}

void nw_pcvolume_shutdown(void)
{
    if (pv.tex[0]) {
        glDeleteTextures(4, pv.tex);
    }
    SDL_free(nw_pcvolume_take());
    memset(&pv, 0, sizeof(pv));
}
