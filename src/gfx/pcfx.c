/* The screen effects on the render thread (gfx/pcfx.h): one program over the view, a pass picked by a uniform. Each
   pass reads the scene's colour and depth from the copies the backend hands it and writes pixels whole, so the GL's
   blend is off and nothing is read from the target drawn into. */
#include "gfx/pcfx.h"

#include <string.h>

#include "gfx/gl.h"
#include "gfx/pcprog.h"

#ifndef GL_SCISSOR_BOX
#define GL_SCISSOR_BOX 0x0C10
#endif

enum { PASS_BLUR, PASS_HAZE, PASS_CANDLES, PASS_GLOW };

static struct {
    GLuint prog, vao, grid_vao, grid_vbo;
    GLsizei grid_verts;
    bool failed;
    GLint pass, scene, depth, mask, view, size, ramp, clear, grid_on, weight, tint, ellipse, sphere, alpha;
    GLint saved_scissor[4];
    GLint scissored;
} fx;

static bool begin(const NwPcFxFrame *f, int pass, bool depth)
{
    if (fx.failed || !f->colour || (depth && !f->depth)) {
        return false;
    }
    if (!fx.prog) {
        fx.prog = nw_pc_program("pcfx.vert.glsl", "pcfx.frag.glsl", NULL, false);
        if (!fx.prog) {
            fx.failed = true;
            return false;
        }
        fx.pass = glGetUniformLocation(fx.prog, "u_pass");
        fx.scene = glGetUniformLocation(fx.prog, "u_scene");
        fx.depth = glGetUniformLocation(fx.prog, "u_depth");
        fx.mask = glGetUniformLocation(fx.prog, "u_mask");
        fx.view = glGetUniformLocation(fx.prog, "u_view");
        fx.size = glGetUniformLocation(fx.prog, "u_size");
        fx.ramp = glGetUniformLocation(fx.prog, "u_ramp");
        fx.clear = glGetUniformLocation(fx.prog, "u_clear");
        fx.grid_on = glGetUniformLocation(fx.prog, "u_grid_on");
        fx.weight = glGetUniformLocation(fx.prog, "u_weight");
        fx.tint = glGetUniformLocation(fx.prog, "u_tint");
        fx.ellipse = glGetUniformLocation(fx.prog, "u_ellipse");
        fx.sphere = glGetUniformLocation(fx.prog, "u_sphere");
        fx.alpha = glGetUniformLocation(fx.prog, "u_alpha");
        glGenVertexArrays(1, &fx.vao);
    }
    glBindVertexArray(fx.vao);
    nw_gl_colour_use(fx.prog);
    glUniform1i(fx.pass, pass);
    glUniform1i(fx.grid_on, 0);
    glUniform4f(fx.view, (float)f->view[0], (float)(f->view[1] + f->view[3]), (float)f->view[2] / f->width,
                (float)f->view[3] / f->height);
    glUniform2fv(fx.size, 1, (const float[2]){ f->width, f->height });
    glActiveTexture(GL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, f->colour);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(fx.scene, 6);
    glActiveTexture(GL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, f->depth);
    if (f->depth) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glUniform1i(fx.depth, 7);
    glUniform1i(fx.mask, 5);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    return true;
}

static void end(void)
{
    glEnable(GL_DEPTH_TEST);
}

static void ramp(const NwPcRamp *r)
{
    glUniform4f(fx.ramp, r->near, r->far, r->zscale, r->zoffset);
    glUniform3fv(fx.clear, 1, (const float[3]){ r->clear ? 1.0f : 0.0f, r->floor_from, r->cut_to });
}

/* The field as the grid it moves, drawn in the whole view's place: two triangles a cell, each node where the field
   puts it (a_node.xy) and showing the frame at its own place (a_node.zw). */
static void grid(const NwPcWarp *w)
{
    static float nodes[NW_PCFX_WARP_ROWS * NW_PCFX_WARP_COLS * 6 * 4];
    static const int corner[6] = { 0, 1, 2, 1, 2, 3 };
    float *n = nodes;
    for (int j = 0; j < w->rows; j++) {
        for (int i = 0; i < w->cols; i++) {
            for (int k = 0; k < 6; k++, n += 4) {
                const int x = i + (corner[k] & 1), y = j + (corner[k] >> 1);
                n[2] = (float)x * w->cell[0];
                n[3] = (float)y * w->cell[1];
                n[0] = n[2] + w->move[y][x][0];
                n[1] = n[3] + w->move[y][x][1];
            }
        }
    }
    fx.grid_verts = (GLsizei)(w->rows * w->cols * 6);
    if (!fx.grid_vao) {
        glGenVertexArrays(1, &fx.grid_vao);
        glGenBuffers(1, &fx.grid_vbo);
        glBindVertexArray(fx.grid_vao);
        glBindBuffer(GL_ARRAY_BUFFER, fx.grid_vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), NULL);
    }
    glBindVertexArray(fx.grid_vao);
    glBindBuffer(GL_ARRAY_BUFFER, fx.grid_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)fx.grid_verts * 4 * sizeof(float)), nodes, GL_STREAM_DRAW);
    glUniform1i(fx.grid_on, 1);
}

/* The draws that follow keep to a rectangle of the frame's pixels (x0, y0, x1, y1), a pixel more each way. */
static bool scissor(const NwPcFxFrame *f, const float rect[4])
{
    const float sx = (float)f->view[2] / f->width, sy = (float)f->view[3] / f->height;
    int x0 = f->view[0] + (int)((rect[0] - 1.0f) * sx), x1 = f->view[0] + (int)((rect[2] + 1.0f) * sx) + 1;
    int y0 = f->view[1] + f->view[3] - (int)((rect[3] + 1.0f) * sy) - 1;
    int y1 = f->view[1] + f->view[3] - (int)((rect[1] - 1.0f) * sy);
    x0 = x0 < f->view[0] ? f->view[0] : x0;
    y0 = y0 < f->view[1] ? f->view[1] : y0;
    x1 = x1 > f->view[0] + f->view[2] ? f->view[0] + f->view[2] : x1;
    y1 = y1 > f->view[1] + f->view[3] ? f->view[1] + f->view[3] : y1;
    if (x1 <= x0 || y1 <= y0) {
        return false;
    }
    glGetIntegerv(GL_SCISSOR_TEST, &fx.scissored);
    glGetIntegerv(GL_SCISSOR_BOX, fx.saved_scissor);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, y0, x1 - x0, y1 - y0);
    return true;
}

static void unscissor(void)
{
    glScissor(fx.saved_scissor[0], fx.saved_scissor[1], fx.saved_scissor[2], fx.saved_scissor[3]);
    if (!fx.scissored) {
        glDisable(GL_SCISSOR_TEST);
    }
}

void nw_pcfx_blur(const NwPcFxFrame *f, const NwPcBlur *blur)
{
    if (!blur->on || !begin(f, PASS_BLUR, true)) {
        return;
    }
    ramp(&blur->ramp);
    glUniform4f(fx.weight, blur->weight, blur->shift, 0.0f, 0.0f);
    glUniform3fv(fx.tint, 1, blur->tint);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    end();
}

void nw_pcfx_haze(const NwPcFxFrame *f, const NwPcHaze *haze)
{
    if (!haze->on || !begin(f, PASS_HAZE, true)) {
        return;
    }
    ramp(&haze->ramp);
    grid(&haze->warp);
    glUniform4f(fx.weight, haze->opacity, haze->by_fog ? 1.0f : 0.0f, haze->from, 0.0f);
    glUniform3fv(fx.tint, 1, haze->tint);
    glDrawArrays(GL_TRIANGLES, 0, fx.grid_verts);
    end();
}

void nw_pcfx_candles(const NwPcFxFrame *f, const NwPcCandles *candles, unsigned mask)
{
    if (!candles->on || !mask || !begin(f, PASS_CANDLES, false)) {
        return;
    }
    if (scissor(f, candles->rect)) {
        grid(&candles->warp);
        glActiveTexture(GL_TEXTURE0 + 5);
        glBindTexture(GL_TEXTURE_2D, mask);
        glActiveTexture(GL_TEXTURE0);
        glDrawArrays(GL_TRIANGLES, 0, fx.grid_verts);
        unscissor();
    }
    end();
}

void nw_pcfx_spot(const NwPcFxFrame *f, const NwPcSpot *s)
{
    const float whole[4] = { 0.0f, 0.0f, f->width, f->height };
    const float reach[4] = { s->centre[0] - s->radius[0], s->centre[1] - s->radius[1], s->centre[0] + s->radius[0],
                             s->centre[1] + s->radius[1] };
    if (!(s->radius[0] > 0.0f) || !(s->radius[1] > 0.0f) || !(s->depth > 0.0f) || !begin(f, PASS_GLOW, true)) {
        return;
    }
    if (scissor(f, s->mode == NW_PCSPOT_DARK ? whole : reach)) {
        glUniform4f(fx.ramp, 0.0f, 1.0f, s->zscale, s->zoffset);
        glUniform4f(fx.ellipse, s->centre[0], s->centre[1], s->radius[0], s->radius[1]);
        glUniform4f(fx.sphere, s->far, s->depth, s->front, (float)s->mode);
        glUniform4f(fx.alpha, s->strength, s->base, s->inner, s->rim);
        glUniform3fv(fx.tint, 1, s->colour);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        unscissor();
    }
    end();
}

void nw_pcfx_shutdown(void)
{
    if (fx.prog) {
        nw_gl_colour_delete(fx.prog);
    }
    if (fx.vao) {
        glDeleteVertexArrays(1, &fx.vao);
    }
    if (fx.grid_vao) {
        glDeleteVertexArrays(1, &fx.grid_vao);
        glDeleteBuffers(1, &fx.grid_vbo);
    }
    memset(&fx, 0, sizeof(fx));
}
