/* The level's sky and fog on the render thread (gfx/pcsky.h): two programs over the whole view, each fragment's ray
   in the world from the inverse of the view's world-to-clip matrix. */
#include "gfx/pcsky.h"

#include <math.h>
#include <string.h>

#include "gfx/gl.h"
#include "gfx/pcprog.h"

static struct {
    GLuint vao;
    GLuint sky, fog;
    bool sky_failed, fog_failed;
    GLint sky_inv, zenith, horizon, ground, power, sun_dir, sun_col;
    GLint fog_inv, depth, colour, range, map, clear;
} ps;

/* The inverse of a 4x4 (any layout: the inverse of the transpose is the transpose of the inverse). */
static bool invert(const float m[16], float out[16])
{
    double a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            a[r][c] = m[r * 4 + c];
            a[r][4 + c] = r == c ? 1.0 : 0.0;
        }
    }
    for (int k = 0; k < 4; k++) {
        int pivot = k;
        for (int r = k + 1; r < 4; r++) {
            pivot = fabs(a[r][k]) > fabs(a[pivot][k]) ? r : pivot;
        }
        if (!(fabs(a[pivot][k]) > 1e-30) || !isfinite(a[pivot][k])) {
            return false;
        }
        for (int c = 0; c < 8; c++) {
            double t = a[k][c];
            a[k][c] = a[pivot][c];
            a[pivot][c] = t;
        }
        double d = a[k][k];
        for (int c = 0; c < 8; c++) {
            a[k][c] /= d;
        }
        for (int r = 0; r < 4; r++) {
            double f = a[r][k];
            for (int c = 0; r != k && c < 8; c++) {
                a[r][c] -= f * a[k][c];
            }
        }
    }
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            out[r * 4 + c] = (float)a[r][4 + c];
            if (!isfinite(out[r * 4 + c])) {
                return false;
            }
        }
    }
    return true;
}

static void begin(void)
{
    if (!ps.vao) {
        glGenVertexArrays(1, &ps.vao);
    }
    glBindVertexArray(ps.vao);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
}

void nw_pcsky_draw(const NwPcSky *sky, const float lv[16])
{
    float inv[16];
    if (!sky->on || ps.sky_failed || !invert(lv, inv)) {
        return;
    }
    if (!ps.sky) {
        ps.sky = nw_pc_program("pcsky.vert.glsl", "pcsky.frag.glsl", "pctone.glsl", false);
        if (!ps.sky) {
            ps.sky_failed = true;
            return;
        }
        ps.sky_inv = glGetUniformLocation(ps.sky, "u_inv");
        ps.zenith = glGetUniformLocation(ps.sky, "u_zenith");
        ps.horizon = glGetUniformLocation(ps.sky, "u_horizon");
        ps.ground = glGetUniformLocation(ps.sky, "u_ground");
        ps.power = glGetUniformLocation(ps.sky, "u_power");
        ps.sun_dir = glGetUniformLocation(ps.sky, "u_sun_dir");
        ps.sun_col = glGetUniformLocation(ps.sky, "u_sun_col");
    }
    begin();
    nw_gl_colour_use(ps.sky);
    glUniformMatrix4fv(ps.sky_inv, 1, GL_FALSE, inv);
    glUniform3fv(ps.zenith, 1, sky->zenith);
    glUniform3fv(ps.horizon, 1, sky->horizon);
    glUniform3fv(ps.ground, 1, sky->ground);
    glUniform1f(ps.power, sky->power);
    glUniform4f(ps.sun_dir, sky->sun_dir[0], sky->sun_dir[1], sky->sun_dir[2], sky->sun ? sky->sun_radius : 0.0f);
    glUniform4f(ps.sun_col, sky->sun_col[0], sky->sun_col[1], sky->sun_col[2], sky->sun_glow);
    /* At the far plane, where nothing has written depth: never over the scene, and what follows draws over it. */
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void nw_pcsky_fog(const NwPcFog *fog, const float lv[16], unsigned depth)
{
    float inv[16];
    if (!fog->on || ps.fog_failed || !invert(lv, inv)) {
        return;
    }
    if (!ps.fog) {
        ps.fog = nw_pc_program("pcsky.vert.glsl", "pcfog.frag.glsl", "pctone.glsl", false);
        if (!ps.fog) {
            ps.fog_failed = true;
            return;
        }
        ps.fog_inv = glGetUniformLocation(ps.fog, "u_inv");
        ps.depth = glGetUniformLocation(ps.fog, "u_depth");
        ps.colour = glGetUniformLocation(ps.fog, "u_colour");
        ps.range = glGetUniformLocation(ps.fog, "u_range");
        ps.map = glGetUniformLocation(ps.fog, "u_map");
        ps.clear = glGetUniformLocation(ps.fog, "u_clear");
    }
    begin();
    nw_gl_colour_use(ps.fog);
    glUniformMatrix4fv(ps.fog_inv, 1, GL_FALSE, inv);
    glUniform3fv(ps.colour, 1, fog->colour);
    glUniform4f(ps.range, fog->near, fog->far, fog->opacity, fog->density);
    glUniform4f(ps.map, fog->zscale, fog->zoffset, (float)fog->model, fog->sky ? 1.0f : 0.0f);
    glUniform3fv(ps.clear, 1, (const float[3]){ fog->clear ? 1.0f : 0.0f, fog->floor_from, fog->cut_to });
    glActiveTexture(GL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glUniform1i(ps.depth, 7);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_DEPTH_TEST);
}

bool nw_pcsky_fog_state(const NwPcFog *fog, const float lv[16], const int view[4], NwGlFog *out)
{
    memset(out, 0, sizeof(*out));
    if (!fog->on || !(fog->opacity > 0.0f) || !invert(lv, out->inv)) {
        return false;
    }
    out->model = fog->model;
    memcpy(out->colour, fog->colour, sizeof(out->colour));
    out->opacity = fog->opacity;
    out->near = fog->near;
    out->far = fog->far;
    out->density = fog->density;
    out->zscale = fog->zscale;
    out->zoffset = fog->zoffset;
    out->clear = fog->clear;
    out->floor_from = fog->floor_from;
    out->cut_to = fog->cut_to;
    for (int k = 0; k < 4; k++) {
        out->view[k] = (float)view[k];
    }
    return true;
}

void nw_pcsky_shutdown(void)
{
    if (ps.sky) {
        nw_gl_colour_delete(ps.sky);
    }
    if (ps.fog) {
        nw_gl_colour_delete(ps.fog);
    }
    if (ps.vao) {
        glDeleteVertexArrays(1, &ps.vao);
    }
    memset(&ps, 0, sizeof(ps));
}
