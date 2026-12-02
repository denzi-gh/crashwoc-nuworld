/* The level's lights in the world (gfx/pcworld.h). */
#include "gfx/pcworld.h"

#include <math.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/packet.h"
#include "gfx/pcshadow.h"

enum { UNIT_LIGHTS = 14, UNIT_CELLS = 15, CELLS = NW_PCWORLD_GRID * NW_PCWORLD_GRID };

#ifndef GL_R16UI
#define GL_R16UI 0x8234
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif

static struct {
    GLuint light_buf, light_tex, cell_buf, cell_tex;
    bool active;
    float origin[2];
    NwPcWorld world; /* the frame's, as uploaded: its ambient, sun and shading go to the uniforms */
    uint16_t cells[CELLS * NW_PCWORLD_STRIDE];
} pw;


static void buffer_texture(GLuint *buf, GLuint *tex, GLenum format, const void *data, size_t size, int unit)
{
    if (!*buf) {
        glGenBuffers(1, buf);
        glGenTextures(1, tex);
    }
    glBindBuffer(GL_TEXTURE_BUFFER, *buf);
    glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)size, data, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_BUFFER, *tex);
    glTexBuffer(GL_TEXTURE_BUFFER, format, *buf);
    glActiveTexture(GL_TEXTURE0);
}

bool nw_pcworld_frame(const NwPacket *p)
{
    pw.active = false;
    const NwPcWorld *w = &p->pcworld;
    if (!w->on) {
        return false;
    }
    uint32_t view = UINT32_MAX;
    for (uint32_t i = 0; i < p->ncmds && view == UINT32_MAX; i++) {
        view = p->cmds[i].pclight != NW_PCLIGHT_NONE ? p->cmds[i].view : UINT32_MAX;
    }
    const float *cam = view < p->nviews ? &p->views[view].cam[12] : (const float[3]){ 0.0f, 0.0f, 0.0f };
    size_t used = offsetof(NwPcWorld, light) + (size_t)w->count * sizeof(w->light[0]);
    memcpy(&pw.world, w, used);
    /* A spot's shadow: its map this frame, when it has one. */
    for (uint32_t i = 0; i < pw.world.count; i++) {
        float listed = pw.world.light[i].kind[1];
        pw.world.light[i].kind[1] = listed >= 0.0f ? (float)nw_pcshadow_spot_map((int)listed) : -1.0f;
    }
    nw_pcworld_bin(&pw.world, cam, pw.origin, pw.cells);
    NwPcWorldLight none = { .pos = { 0 } };
    buffer_texture(&pw.light_buf, &pw.light_tex, GL_RGBA32F, pw.world.count ? (const void *)pw.world.light : &none,
                   SDL_max(pw.world.count, 1u) * sizeof(NwPcWorldLight), UNIT_LIGHTS);
    buffer_texture(&pw.cell_buf, &pw.cell_tex, GL_R16UI, pw.cells, sizeof(pw.cells), UNIT_CELLS);
    pw.active = true;
    return true;
}

bool nw_pcworld_active(void)
{
    return pw.active;
}

void nw_pcworld_locate(unsigned program, NwPcWorldLocations *loc)
{
    loc->lights = glGetUniformLocation(program, "u_world_lights");
    loc->cells = glGetUniformLocation(program, "u_world_cells");
    loc->grid = glGetUniformLocation(program, "u_world_grid");
    loc->ambient = glGetUniformLocation(program, "u_world_ambient");
    loc->sun_dir = glGetUniformLocation(program, "u_world_sun_dir");
    loc->sun_col = glGetUniformLocation(program, "u_world_sun_col");
    loc->shading = glGetUniformLocation(program, "u_world_shading");
}

void nw_pcworld_bind(const NwPcWorldLocations *loc)
{
    if (!pw.active) {
        glUniform4f(loc->grid, 0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    glActiveTexture(GL_TEXTURE0 + UNIT_LIGHTS);
    glBindTexture(GL_TEXTURE_BUFFER, pw.light_tex);
    glActiveTexture(GL_TEXTURE0 + UNIT_CELLS);
    glBindTexture(GL_TEXTURE_BUFFER, pw.cell_tex);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(loc->lights, UNIT_LIGHTS);
    glUniform1i(loc->cells, UNIT_CELLS);
    glUniform4f(loc->grid, pw.origin[0], pw.origin[1], 1.0f / NW_PCWORLD_CELL, 1.0f);
    glUniform4fv(loc->ambient, 1, pw.world.ambient);
    glUniform4fv(loc->sun_dir, 1, pw.world.sun_dir);
    glUniform4fv(loc->sun_col, 1, pw.world.sun_col);
    glUniform4fv(loc->shading, 1, pw.world.shading);
}

void nw_pcworld_shutdown(void)
{
    if (pw.light_buf) {
        glDeleteBuffers(1, &pw.light_buf);
        glDeleteTextures(1, &pw.light_tex);
    }
    if (pw.cell_buf) {
        glDeleteBuffers(1, &pw.cell_buf);
        glDeleteTextures(1, &pw.cell_tex);
    }
    memset(&pw, 0, sizeof(pw));
}
