/* Exercise the actual GPU passes: metering, adaptation, limits, resets and bloom energy/spread. No game data.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "gfx/gl.h"
#include "gfx/pcprog.h"
#include "gfx/postfx.h"

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            fprintf(stderr, "postfx-gl:%d: %s\n", __LINE__, #c);                                             \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
static GLuint image, read_fbo;
static float pixels[128 * 128 * 4];

static void fill(float value)
{
    for (unsigned i = 0; i < 128 * 128; i++) {
        pixels[i * 4] = pixels[i * 4 + 1] = pixels[i * 4 + 2] = value;
        pixels[i * 4 + 3] = 0.375f;
    }
}
static void upload(void)
{
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, image);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 128, 128, 0, GL_RGBA, GL_FLOAT, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}
static float read_red(GLuint tex, int x, int y)
{
    float pixel[4];
    glBindFramebuffer(GL_FRAMEBUFFER, read_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    return pixel[0];
}

static GLuint display_program(void)
{
    const char *vert =
        "#version 330 core\nout vec2 v_pos; void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); "
        "v_pos=p*128.0; gl_Position=vec4(p*2.0-1.0,0,1); }";
    char *path = NULL;
    SDL_asprintf(&path, "%sshaders/present.frag.glsl", SDL_GetBasePath());
    char *frag = SDL_LoadFile(path, NULL);
    SDL_free(path);
    if (!frag)
        return 0;
    GLuint shaders[2], program = glCreateProgram();
    for (int i = 0; i < 2; i++) {
        shaders[i] = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const char *parts[] = {"#version 330 core\n", frag};
        glShaderSource(shaders[i], i ? 2 : 1, i ? parts : &vert, NULL);
        glCompileShader(shaders[i]);
        GLint ok;
        glGetShaderiv(shaders[i], GL_COMPILE_STATUS, &ok);
        if (!ok)
            return 0;
        glAttachShader(program, shaders[i]);
        glDeleteShader(shaders[i]);
    }
    SDL_free(frag);
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    return ok ? program : 0;
}
static void input(unsigned unit, GLuint texture)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}
static int display_composition(NwHdrEffects e, const int full[4])
{
    GLuint program = display_program(), output;
    CHECK(program);
    glGenTextures(1, &output);
    input(0, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 128, 128, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    fill(0.018f);
    upload();
    e.auto_exposure = true;
    e.bloom_strength = 0;
    NwHdrPostOutput p = nw_postfx_apply(image, full, &e, 1, 2, 7, true);
    for (int bias = 1; bias <= 2; bias++) {
        glBindFramebuffer(GL_FRAMEBUFFER, read_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
        glViewport(0, 0, 128, 128);
        glUseProgram(program);
        input(0, image);
        input(1, p.exposure);
        input(2, p.bloom);
        glUniform1i(glGetUniformLocation(program, "u_surf"), 0);
        glUniform1i(glGetUniformLocation(program, "u_exposure"), 1);
        glUniform1i(glGetUniformLocation(program, "u_bloom"), 2);
        glUniform4f(glGetUniformLocation(program, "u_rect"), 0, 0, 128, 128);
        glUniform4f(glGetUniformLocation(program, "u_post_rect"), 0, 0, 128, 128);
        glUniform4f(glGetUniformLocation(program, "u_tone"), 1, (float)bias, 0.6f, 0);
        glUniform1i(glGetUniformLocation(program, "u_post_mask"), p.mask);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t pixel[4];
        glReadPixels(64, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        CHECK(abs((int)pixel[0] - (int)lroundf(255 * powf(0.18f * bias, 1 / 2.2f))) <= 1);
        CHECK(abs((int)pixel[3] - 96) <= 1);
    }
    /* A white interface over the display does not enter the next scene's exposure meter. */
    glClearColor(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    p = nw_postfx_apply(image, full, &e, 1, 2.1, 7, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0) - log2f(10.0f)) < 0.01f);
    fill(0);
    for (int y = 56; y < 72; y++)
        for (int x = 56; x < 72; x++)
            for (int c = 0; c < 3; c++)
                pixels[(y * 128 + x) * 4 + c] = 4;
    upload();
    e.auto_exposure = false;
    e.bloom_strength = 0.08f;
    p = nw_postfx_apply(image, full, &e, 1, 2.2, 7, false);
    glBindFramebuffer(GL_FRAMEBUFFER, read_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    glViewport(0, 0, 128, 128);
    glUseProgram(program);
    input(0, image);
    input(2, p.bloom);
    glUniform4f(glGetUniformLocation(program, "u_tone"), 1, 1, 0.6f, 0);
    glUniform1f(glGetUniformLocation(program, "u_bloom_strength"), 0.08f);
    glUniform1i(glGetUniformLocation(program, "u_post_mask"), 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    uint8_t halo[4];
    glReadPixels(44, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, halo);
    CHECK(halo[0] > 0);
    glUniform1i(glGetUniformLocation(program, "u_post_mask"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(44, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, halo);
    CHECK(halo[0] == 0);
    glDeleteProgram(program);
    glDeleteTextures(1, &output);
    puts("postfx-gl: final composition, exposure bias, alpha, UI exclusion and bloom halo passed");
    return 0;
}

/* The glow of the parts that shine: laid over the frame it was drawn for, wider than the part. */
static int glow(void)
{
    GLuint output, fbo;
    glGenTextures(1, &output);
    input(0, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 128, 128, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    glViewport(0, 0, 128, 128);
    glClearColor(0, 0, 0, 0.5f);
    glClear(GL_COLOR_BUFFER_BIT);
    CHECK(nw_postfx_glow_begin());
    glEnable(GL_SCISSOR_TEST);
    glScissor(60, 60, 8, 8);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    nw_postfx_glow_end(false);
    uint8_t at[4], near[4], far[4], again[4];
    glReadPixels(64, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, at);
    glReadPixels(72, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, near);
    glReadPixels(100, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, far);
    CHECK(nw_postfx_glow_begin()); /* no light: nothing added, nothing left of the last */
    nw_postfx_glow_end(false);
    glReadPixels(64, 64, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, again);
    CHECK(at[0] > near[0] && near[0] > far[0] && near[0] > 4 && near[1] == 0);
    CHECK(abs((int)at[3] - 128) <= 1 && !memcmp(at, again, 4));
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &output);
    puts("postfx-gl: glow spread, alpha and fresh start passed");
    return 0;
}

static int exercise(void)
{
    const int full[4] = {0, 0, 128, 128};
    NwHdrEffects e = {.bloom_threshold = 1,
                      .bloom_knee = 0.5f,
                      .auto_exposure = true,
                      .exposure_key = 0.18f,
                      .exposure_min = -4,
                      .exposure_max = 4,
                      .exposure_speed = 1.5f};
    fill(0.18f);
    upload();
    NwHdrPostOutput p = nw_postfx_apply(image, full, &e, 1, 0, 1, false);
    CHECK(p.mask == 2 && fabsf(read_red(p.exposure, 0, 0)) < 0.01f);
    fill(0.018f);
    upload();
    p = nw_postfx_apply(image, full, &e, 1, 0.15, 1, false);
    float once = read_red(p.exposure, 0, 0);
    CHECK(once > 0.5f && once < 1.0f); /* approaches 3.322 EV gradually */
    nw_postfx_reset();
    fill(0.18f);
    upload();
    nw_postfx_apply(image, full, &e, 1, 0, 1, false);
    fill(0.018f);
    upload();
    for (int i = 1; i <= 15; i++)
        p = nw_postfx_apply(image, full, &e, 1, i * 0.01, 1, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0) - once) < 0.01f); /* independent of redraw frequency */
    p = nw_postfx_apply(image, full, &e, 1, 0.15, 1, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0) - once) < 0.01f); /* repeated packet: no extra adaptation */
    p = nw_postfx_apply(image, full, &e, 1, 0.2, 2, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0) - log2f(10.0f)) < 0.01f); /* a new level initializes immediately */
    fill(4);
    upload();
    p = nw_postfx_apply(image, full, &e, 1, 0.25, 2, true);
    CHECK(fabsf(read_red(p.exposure, 0, 0) + 4) < 0.01f); /* bright scene, lower bound and camera cut */
    fill(0);
    upload();
    p = nw_postfx_apply(image, full, &e, 1, 0.3, 3, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0) - 4) < 0.01f); /* black scene remains finite and bounded */
    /* A non-power-of-two visible rectangle amid bright allocation padding must meter just the scene. */
    fill(64);
    const int rect[4] = {17, 23, 67, 59};
    for (int y = 23; y < 82; y++)
        for (int x = 17; x < 84; x++)
            for (int c = 0; c < 3; c++)
                pixels[(y * 128 + x) * 4 + c] = 0.18f;
    upload();
    p = nw_postfx_apply(image, rect, &e, 1, 0.4, 4, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0)) < 0.01f);
    e.auto_exposure = false;
    p = nw_postfx_apply(image, full, &e, 1, 0.5, 4, false);
    CHECK(p.mask == 0);
    e.auto_exposure = true;
    p = nw_postfx_apply(image, rect, &e, 1, 0.6, 4, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0)) < 0.01f);
    /* A reduced frame rate follows the same time response; tighter live limits clamp history too. */
    nw_postfx_reset();
    fill(0.18f);
    upload();
    nw_postfx_apply(image, full, &e, 1, 0, 9, false);
    fill(0.018f);
    upload();
    p = nw_postfx_apply(image, full, &e, 1, 0.5, 9, false);
    float slow = read_red(p.exposure, 0, 0);
    nw_postfx_reset();
    fill(0.18f);
    upload();
    nw_postfx_apply(image, full, &e, 1, 0, 9, false);
    fill(0.018f);
    upload();
    nw_postfx_apply(image, full, &e, 1, 0.25, 9, false);
    p = nw_postfx_apply(image, full, &e, 1, 0.5, 9, false);
    CHECK(fabsf(read_red(p.exposure, 0, 0) - slow) < 0.01f);
    e.exposure_max = 0.5f;
    p = nw_postfx_apply(image, full, &e, 1, 0.51, 9, false);
    CHECK(read_red(p.exposure, 0, 0) <= 0.5f);
    e.exposure_max = 4;
    puts("postfx-gl: metering, temporal adaptation, bounds, reset and padding passed");
    e.auto_exposure = false;
    e.bloom_strength = 0.08f;
    fill(0.25f);
    upload();
    p = nw_postfx_apply(image, full, &e, 1, 1, 5, false);
    CHECK(p.mask == 1 && fabsf(read_red(p.bloom, 32, 32)) < 1e-6f);
    fill(0);
    for (int y = 56; y < 72; y++)
        for (int x = 56; x < 72; x++)
            for (int c = 0; c < 3; c++)
                pixels[(y * 128 + x) * 4 + c] = 4;
    upload();
    p = nw_postfx_apply(image, full, &e, 1, 1.1, 5, false);
    CHECK(read_red(p.bloom, 32, 32) > 1.0f);
    CHECK(read_red(p.bloom, 22, 32) > 0.001f); /* halo outside the original bright rectangle */
    CHECK(read_red(image, 44, 64) == 0 && read_red(image, 64, 64) == 4); /* source/history untouched */
    float pixel[4];
    glReadPixels(64, 64, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    CHECK(pixel[3] == 0.375f);
    e.auto_exposure = true;
    p = nw_postfx_apply(image, full, &e, 1, 1.2, 6, false);
    CHECK(p.mask == 3 && isfinite(read_red(p.exposure, 0, 0)) && isfinite(read_red(p.bloom, 32, 32)));
    CHECK(!glow());
    CHECK(display_composition(e, full) == 0);
    CHECK(glGetError() == GL_NO_ERROR);
    puts("postfx-gl: bloom threshold, HDR energy, spread, alpha and combined effects passed");
    return 0;
}
/* A build started ahead is the one handed over, once; one that cannot be made gives none; the rest can be dropped. */
static int builds_ahead(void)
{
    nw_pc_program_raw_start("post.vert.glsl", "postmeter.frag.glsl");
    nw_pc_program_raw_start("post.vert.glsl", "postmeter.frag.glsl");
    nw_pc_program_raw_start("post.vert.glsl", "no such shader");
    nw_pc_program_start("cloudvol.vert.glsl", "cloudvol.frag.glsl", NULL, false);
    GLuint first = nw_pc_program_raw("post.vert.glsl", "postmeter.frag.glsl");
    GLuint second = nw_pc_program_raw("post.vert.glsl", "postmeter.frag.glsl");
    CHECK(first && second && first != second && nw_gl_built(first));
    CHECK(glGetUniformLocation(first, "u_source") >= 0 && glGetUniformLocation(second, "u_source") >= 0);
    CHECK(!nw_pc_program_raw("post.vert.glsl", "no such shader"));
    nw_gl_colour_delete(first);
    nw_gl_colour_delete(second);
    nw_pc_program_shutdown();
    GLuint again = nw_pc_program("cloudvol.vert.glsl", "cloudvol.frag.glsl", NULL, false);
    CHECK(again);
    nw_gl_colour_delete(again);
    nw_postfx_start(); /* for exercise() */
    CHECK(glGetError() == GL_NO_ERROR);
    puts("postfx-gl: programs built ahead passed");
    return 0;
}
int main(void)
{
    if (!SDL_Init(SDL_INIT_VIDEO))
        return 77;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *w = SDL_CreateWindow("HDR effects test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = w ? SDL_GL_CreateContext(w) : NULL;
    if (!context || !nw_gl_load())
        return 77;
    printf("postfx-gl: %s\n", glGetString(GL_RENDERER));
    glGenTextures(1, &image);
    glGenFramebuffers(1, &read_fbo);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    int result = builds_ahead();
    result = result ? result : exercise();
    nw_postfx_shutdown();
    glDeleteFramebuffers(1, &read_fbo);
    glDeleteTextures(1, &image);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(w);
    SDL_Quit();
    return result;
}
