/* Uka Uka's aura, render thread (gfx/ukaaura.h). */
#include "gfx/ukaaura.h"

#include <math.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pcprog.h"
#include "gfx/pctarget.h"
#include "platform/log.h"

/* The mask in its bind space, in the models' units: the middle and the half sizes of the box that holds the wooden
   face and its beard (the bones stand a little out of it). The aura is the halo round the oval the shader shapes
   in that box. */
static const float AURA_CENTRE[3] = { 0.0f, -0.0075f, 0.0f };
static const float AURA_HALF[3] = { 0.19f, 0.2325f, 0.05f };
/* How far from that box anything of it may show (ukaaura.frag.glsl's LIMIT, with room to spare): the rectangle
   drawn on the screen holds the box grown by it. */
#define AURA_REACH 0.25f
/* A corner of that box no farther before the eye than this (clip w) has no place on the screen: the whole view is
   drawn then, and the shader finds the aura in it. */
#define AURA_NEAR_W 1e-4

enum { UNIT_DEPTH = 16 };

static struct {
    GLuint prog, vao, vbo;
    GLint rect, z, inv, eye, centre, half, view, wide;
    bool tried;
    NwPcTarget depth; /* the frame's depth as the aura finds it: the mask's and the scene's */
    bool depth_ok;    /* false once a copy was refused, until the frame's size changes */
} aura = { .depth_ok = true };

static bool aura_program(void)
{
    if (aura.tried) {
        return aura.prog != 0;
    }
    aura.tried = true;
    GLuint prog = nw_pc_program("ukaaura.vert.glsl", "ukaaura.frag.glsl", NULL, false);
    if (!prog) {
        return false;
    }
    aura.rect = glGetUniformLocation(prog, "u_rect");
    aura.z = glGetUniformLocation(prog, "u_z");
    aura.inv = glGetUniformLocation(prog, "u_inv");
    aura.eye = glGetUniformLocation(prog, "u_eye");
    aura.centre = glGetUniformLocation(prog, "u_centre");
    aura.half = glGetUniformLocation(prog, "u_half");
    aura.view = glGetUniformLocation(prog, "u_view");
    aura.wide = glGetUniformLocation(prog, "u_wide");
    nw_gl_colour_use(prog);
    glUniform1i(glGetUniformLocation(prog, "u_depth"), UNIT_DEPTH);
    /* the rectangle's corners, as a strip */
    static const float corners[8] = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f };
    glGenVertexArrays(1, &aura.vao);
    glGenBuffers(1, &aura.vbo);
    glBindVertexArray(aura.vao);
    glBindBuffer(GL_ARRAY_BUFFER, aura.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    aura.prog = prog;
    nw_log_info(NW_LOG_GFX, "ukaaura: Uka Uka's halo is drawn as his aura");
    return true;
}

/* The frame's depth under the viewport vp, copied for the shader to read (resolved if the frame is multisampled). */
static bool aura_depth(const GLint vp[4])
{
    const NwPcTargetDesc *was = nw_pctarget_desc(aura.depth);
    if (!was || was->width != vp[2] || was->height != vp[3]) {
        NwPcTargetDesc d = { .role = "aura_depth_copy", .width = vp[2], .height = vp[3], .depth = true,
                             .encoding = NW_PCE_DATA };
        aura.depth_ok = nw_pctarget_ensure(&aura.depth, &d, false);
    }
    if (!aura.depth_ok) {
        return false;
    }
    bool ok = true;
    nw_pctarget_grab(aura.depth, vp, NULL, NW_PCT_DEPTH, false, &ok);
    if (!ok) {
        aura.depth_ok = false;
        nw_log_warn(NW_LOG_GFX, "ukaaura: the frame's depth cannot be copied; the halo's card is drawn instead");
    }
    return ok;
}

/* out = a x b: row-major, row vectors (a first). */
static void aura_mul(const float a[16], const float b[16], double out[16])
{
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            double sum = 0.0;
            for (int k = 0; k < 4; k++) {
                sum += (double)a[r * 4 + k] * (double)b[k * 4 + c];
            }
            out[r * 4 + c] = sum;
        }
    }
}

/* m's inverse by elimination with the largest pivot of each column; false when it has none. */
static bool aura_invert(const double m[16], double out[16])
{
    double a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            a[r][c] = m[r * 4 + c];
            a[r][4 + c] = r == c ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; col++) {
        int pivot = col;
        for (int r = col + 1; r < 4; r++) {
            pivot = fabs(a[r][col]) > fabs(a[pivot][col]) ? r : pivot;
        }
        if (!(fabs(a[pivot][col]) > 1e-300)) {
            return false;
        }
        for (int c = 0; c < 8; c++) {
            double keep = a[col][c];
            a[col][c] = a[pivot][c];
            a[pivot][c] = keep;
        }
        double scale = 1.0 / a[col][col];
        for (int c = 0; c < 8; c++) {
            a[col][c] *= scale;
        }
        for (int r = 0; r < 4; r++) {
            double f = r == col ? 0.0 : a[r][col];
            for (int c = 0; c < 8 && f != 0.0; c++) {
                a[r][c] -= f * a[col][c];
            }
        }
    }
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            out[r * 4 + c] = a[r][4 + c];
            if (!isfinite(out[r * 4 + c])) {
                return false;
            }
        }
    }
    return true;
}

/* Where the aura's box falls on the screen under m (bind space to clip space): rect its rectangle in normalised
   device coordinates (x0, y0, x1, y1), *z its middle's depth there. False when none of it is in sight. */
static bool aura_rect(const double m[16], float rect[4], float *z)
{
    double lo[2] = { 1.0, 1.0 }, hi[2] = { -1.0, -1.0 };
    bool whole = false, before = false;
    for (int corner = 0; corner < 8; corner++) {
        double p[3], clip[4];
        for (int k = 0; k < 3; k++) {
            double side = (corner >> k) & 1 ? 1.0 : -1.0;
            p[k] = (double)AURA_CENTRE[k] + side * ((double)AURA_HALF[k] + (double)AURA_REACH);
        }
        for (int c = 0; c < 4; c++) {
            clip[c] = p[0] * m[c] + p[1] * m[4 + c] + p[2] * m[8 + c] + m[12 + c];
        }
        if (!(clip[3] > AURA_NEAR_W)) {
            whole = true; /* at or behind the eye */
            continue;
        }
        before = true;
        for (int k = 0; k < 2; k++) {
            lo[k] = fmin(lo[k], clip[k] / clip[3]);
            hi[k] = fmax(hi[k], clip[k] / clip[3]);
        }
    }
    if (!before) {
        return false; /* all of it behind the eye */
    }
    for (int k = 0; k < 2; k++) {
        lo[k] = whole ? -1.0 : fmax(lo[k], -1.0);
        hi[k] = whole ? 1.0 : fmin(hi[k], 1.0);
        if (!(lo[k] < hi[k])) {
            return false; /* off the screen */
        }
    }
    rect[0] = (float)lo[0];
    rect[1] = (float)lo[1];
    rect[2] = (float)hi[0];
    rect[3] = (float)hi[1];
    double w = AURA_CENTRE[0] * m[3] + AURA_CENTRE[1] * m[7] + AURA_CENTRE[2] * m[11] + m[15];
    double depth = AURA_CENTRE[0] * m[2] + AURA_CENTRE[1] * m[6] + AURA_CENTRE[2] * m[10] + m[14];
    *z = w > AURA_NEAR_W ? (float)fmin(fmax(depth / w, -1.0), 1.0) : -1.0f;
    return true;
}

bool nw_ukaaura_draw(const NwGpuAura *mark, const float (*joints)[16], uint32_t count, const float lv[16],
                     float opacity, float seconds)
{
    if (!mark->on || mark->joint >= count || !aura_program()) {
        return false;
    }
    double m[16], inverse[16];
    aura_mul(joints[mark->joint], lv, m);
    /* The eye is what the clip point (0, 0, 1, 0) comes from: the inverse's third row. A view with no eye (its rays
       parallel) is not one the aura is worked for. */
    if (!aura_invert(m, inverse) || !(fabs(inverse[11]) > 1e-12)) {
        return false;
    }
    const double *eye = &inverse[8];
    float rect[4], z;
    if (!(opacity > 0.0f) || !aura_rect(m, rect, &z)) {
        return true; /* nothing of it to see */
    }
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0 || !aura_depth(vp)) {
        return false;
    }
    float inv[16];
    for (int k = 0; k < 16; k++) {
        inv[k] = (float)inverse[k];
    }

    nw_gl_colour_use(aura.prog);
    glUniform4fv(aura.rect, 1, rect);
    glUniform1f(aura.z, z);
    glUniformMatrix4fv(aura.inv, 1, GL_FALSE, inv);
    const float from[3] = { (float)(eye[0] / eye[3]), (float)(eye[1] / eye[3]), (float)(eye[2] / eye[3]) };
    glUniform3fv(aura.eye, 1, from);
    glUniform4f(aura.centre, AURA_CENTRE[0], AURA_CENTRE[1], AURA_CENTRE[2], seconds);
    glUniform4f(aura.half, AURA_HALF[0], AURA_HALF[1], AURA_HALF[2], SDL_min(opacity, 1.0f));
    glUniform4f(aura.view, (float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3]);
    glUniform1i(aura.wide, nw_pctarget_multisampled(nw_pctarget_current()));

    /* Light laid over the frame: its colour as the shader weighs it, the frame kept by what its alpha leaves; the
       frame's own alpha and depth untouched. It takes no depth test: the shader weighs it by the depth behind each
       pixel, and works its fog itself, at the mask's depth. */
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    nw_gl_fog_draw(NW_GL_FOG_OWN, GL_FUNC_ADD, GL_ONE_MINUS_SRC_ALPHA);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);

    GLint previous = 0;
    glActiveTexture(GL_TEXTURE0 + UNIT_DEPTH);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, nw_pctarget_depth(aura.depth));
    glBindVertexArray(aura.vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindTexture(GL_TEXTURE_2D, (GLuint)previous);
    glActiveTexture(GL_TEXTURE0);

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    return true;
}

void nw_ukaaura_shutdown(void)
{
    if (aura.prog) {
        nw_gl_colour_delete(aura.prog);
        glDeleteVertexArrays(1, &aura.vao);
        glDeleteBuffers(1, &aura.vbo);
    }
    nw_pctarget_free(&aura.depth);
    SDL_zero(aura);
    aura.depth_ok = true;
}
