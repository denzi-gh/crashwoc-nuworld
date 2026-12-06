/* The irradiance volume on the render thread (gfx/pcvolume.h): four RGBA16F 3D textures, uploaded when a new volume
   is handed over. A volume with responses has four more for them, and four that hold the probes weighed again for
   the sky as it is: those are drawn here, a slice of the grid at a time, when the sky's colours change. */
#include "gfx/pcvolume.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/packet.h"
#include "gfx/pcprog.h"
#include "gfx/pcvolume_internal.h"
#include "platform/log.h"

enum { UNIT_FIRST = 7, UNIT_RESPONSE = 11 }; /* the responses' units only while the probes are weighed */

#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif

static struct {
    GLuint tex[4];      /* the probes as baked */
    GLuint response[4]; /* what each colour of the sky gave them; 0 while the volume has none */
    GLuint weighed[4];  /* the probes for the sky's colours of weighed_for */
    GLuint fbo, vao, program; /* the weighed textures' layers as one target, and the pass that fills them */
    uint32_t fbo_of;          /* the serial of the volume whose textures the target holds, 0 none */
    GLint change;
    bool failed;        /* the pass cannot be made here: every volume stays its moment */
    uint32_t failed_of; /* the serial of a volume this GL cannot draw into: that one stays its moment */
    uint32_t serial;    /* the volume in the textures, 0 none */
    NwPcVolume volume;
    bool weighed_made;
    float weighed_for[NW_PCVOLUME_COLOURS][3];
    bool asked; /* the frame before gave a sky, asked_for, at the hand-over asked_step */
    float asked_for[NW_PCVOLUME_COLOURS][3];
    uint32_t asked_step;
    bool follows; /* this frame the shaders read the weighed probes */
    bool active;
} pv;

/* One of a set of four 3D textures on its unit, with the volume's size; data NULL: storage only. */
static void texture(GLuint name, int unit, const NwPcVolume *v, const float *data)
{
    glActiveTexture(GL_TEXTURE0 + (GLenum)unit);
    glBindTexture(GL_TEXTURE_3D, name);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, (GLsizei)v->n[0], (GLsizei)v->n[1], (GLsizei)v->n[2], 0, GL_RGBA,
                 GL_FLOAT, data);
}

static void upload(const NwPcVolumeData *d)
{
    const NwPcVolume *v = &d->volume;
    size_t count = (size_t)v->n[0] * v->n[1] * v->n[2];
    if (!pv.tex[0]) {
        glGenTextures(4, pv.tex);
    }
    for (int k = 0; k < 4; k++) {
        texture(pv.tex[k], UNIT_FIRST + k, v, d->planes + (size_t)k * count * 4);
    }
    if (v->response && !pv.response[0]) {
        glGenTextures(4, pv.response);
        glGenTextures(4, pv.weighed);
    } else if (!v->response && pv.response[0]) {
        glDeleteTextures(4, pv.response);
        glDeleteTextures(4, pv.weighed);
        memset(pv.response, 0, sizeof(pv.response));
        memset(pv.weighed, 0, sizeof(pv.weighed));
    }
    for (int k = 0; v->response && k < 4; k++) {
        texture(pv.response[k], UNIT_RESPONSE + k, v, d->planes + (size_t)(4 + k) * count * 4);
        texture(pv.weighed[k], UNIT_RESPONSE + k, v, NULL);
        glBindTexture(GL_TEXTURE_3D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    pv.volume = *v;
    pv.serial = v->serial;
    pv.weighed_made = false;
    pv.asked = false;
    pv.fbo_of = 0; /* the textures may be new ones, whatever the serial: a scene's volume comes back with its own */
}

/* Two skies far enough apart to show: a colour moved by more than a 256th of itself, which is under half a step of
   an 8-bit frame however much of a pixel that colour lights. */
static bool apart(const float a[NW_PCVOLUME_COLOURS][3], const float b[NW_PCVOLUME_COLOURS][3])
{
    for (int t = 0; t < NW_PCVOLUME_COLOURS; t++) {
        for (int c = 0; c < 3; c++) {
            if (SDL_fabsf(a[t][c] - b[t][c]) > SDL_max(SDL_fabsf(b[t][c]), 1e-3f) / 256.0f) {
                return true;
            }
        }
    }
    return false;
}

/* The probes weighed again into pv.weighed: each colour's change since the bake times its response, on top of the
   bake. false when the pass cannot be made. *bound: a framebuffer of this file's was bound on the way. */
static bool weigh(const float change[NW_PCVOLUME_COLOURS][3], bool *bound)
{
    static const GLenum buffers[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1, GL_COLOR_ATTACHMENT0 + 2,
                                       GL_COLOR_ATTACHMENT0 + 3 };
    if (pv.failed || pv.failed_of == pv.serial) {
        return false;
    }
    if (!pv.program) {
        pv.program = nw_pc_program_layers("pcvolmix.vert.glsl", "pcvolmix.geom.glsl", "pcvolmix.frag.glsl");
        if (!pv.program) {
            pv.failed = true;
            return false;
        }
        static const char *const names[8] = { "u_probe0",    "u_probe1",    "u_probe2",    "u_probe3",
                                              "u_response0", "u_response1", "u_response2", "u_response3" };
        nw_gl_colour_use(pv.program);
        for (int k = 0; k < 8; k++) {
            glUniform1i(glGetUniformLocation(pv.program, names[k]), UNIT_FIRST + k);
        }
        pv.change = glGetUniformLocation(pv.program, "u_change");
        glGenFramebuffers(1, &pv.fbo);
        glGenVertexArrays(1, &pv.vao);
    }
    const NwPcVolume *v = &pv.volume;
    glBindFramebuffer(GL_FRAMEBUFFER, pv.fbo);
    *bound = true;
    if (pv.fbo_of != pv.serial) {
        /* Every layer of the four textures at once: the geometry stage sends each slice to its own. */
        for (int k = 0; k < 4; k++) {
            glFramebufferTexture(GL_FRAMEBUFFER, buffers[k], pv.weighed[k], 0);
        }
        glDrawBuffers(4, buffers);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            nw_log_warn(NW_LOG_GFX, "pcvolume: this GL cannot draw into the volume's textures: the indirect light "
                        "stays as baked");
            pv.failed_of = pv.serial; /* this volume's size, perhaps: the next one is tried afresh */
            return false;
        }
        pv.fbo_of = pv.serial;
    }
    glViewport(0, 0, (GLsizei)v->n[0], (GLsizei)v->n[1]);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); /* the caller's wireframe view would write the triangle's outline */
    glBindVertexArray(pv.vao);
    nw_gl_colour_use(pv.program);
    for (int k = 0; k < 4; k++) {
        glActiveTexture(GL_TEXTURE0 + UNIT_FIRST + k);
        glBindTexture(GL_TEXTURE_3D, pv.tex[k]);
        glActiveTexture(GL_TEXTURE0 + UNIT_RESPONSE + k);
        glBindTexture(GL_TEXTURE_3D, pv.response[k]);
    }
    glUniform3fv(pv.change, NW_PCVOLUME_COLOURS, &change[0][0]);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 3, (GLsizei)v->n[2]);
    for (int k = 0; k < 4; k++) {
        glActiveTexture(GL_TEXTURE0 + UNIT_RESPONSE + k);
        glBindTexture(GL_TEXTURE_3D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_DEPTH_TEST);
    return true;
}

bool nw_pcvolume_frame(const NwPacket *p)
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
    pv.follows = false;
    if (!pv.active || !pv.volume.response || !p->pcvolume.sky) {
        pv.asked = false;
        return false;
    }
    /* A sky that moves is followed in steps too small to see, and met exactly once it rests: a drive that turns the
       day does not weigh the volume every frame. */
    /* A packet drawn again between two steps of the game says nothing new: its sky is not one that came to rest. */
    const bool again = pv.asked && p->pcvolume.step == pv.asked_step;
    const bool rests = !again && pv.asked && !memcmp(pv.asked_for, p->pcvolume.colour, sizeof(pv.asked_for));
    memcpy(pv.asked_for, p->pcvolume.colour, sizeof(pv.asked_for));
    pv.asked_step = p->pcvolume.step;
    pv.asked = true;
    /* The sky as the bake had it: the bake itself, and no draw. The game and the bake tool come to a colour by the
       same products in another order, so the last digits of a float do not count as a change. */
    float change[NW_PCVOLUME_COLOURS][3];
    bool any = false;
    for (int t = 0; t < NW_PCVOLUME_COLOURS; t++) {
        for (int c = 0; c < 3; c++) {
            const float was = pv.volume.moment[t][c];
            change[t][c] = p->pcvolume.colour[t][c] - was;
            any |= SDL_fabsf(change[t][c]) > SDL_max(SDL_fabsf(was), 1e-3f) * 1e-5f;
        }
    }
    if (!any) {
        return false;
    }
    bool bound = false;
    if (!pv.weighed_made || apart(p->pcvolume.colour, pv.weighed_for) ||
        (rests && memcmp(pv.weighed_for, p->pcvolume.colour, sizeof(pv.weighed_for)) != 0)) {
        if (!weigh(change, &bound)) {
            return bound;
        }
        memcpy(pv.weighed_for, p->pcvolume.colour, sizeof(pv.weighed_for));
        pv.weighed_made = true;
    }
    pv.follows = true;
    return bound;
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
        glBindTexture(GL_TEXTURE_3D, !pv.active ? 0 : pv.follows ? pv.weighed[k] : pv.tex[k]);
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
    if (pv.response[0]) {
        glDeleteTextures(4, pv.response);
        glDeleteTextures(4, pv.weighed);
    }
    if (pv.program) {
        glDeleteProgram(pv.program);
        glDeleteFramebuffers(1, &pv.fbo);
        glDeleteVertexArrays(1, &pv.vao);
    }
    SDL_free(nw_pcvolume_take());
    memset(&pv, 0, sizeof(pv));
}
