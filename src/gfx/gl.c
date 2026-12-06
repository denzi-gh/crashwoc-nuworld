#include "gfx/gl.h"

#include <SDL3/SDL.h>

#include "platform/log.h"

#define NW_GL_DEFINE(ret, name, params) PFN_nw_##name nw_##name;
NW_GL_FUNCTIONS(NW_GL_DEFINE)
#undef NW_GL_DEFINE

bool nw_gl_load(void)
{
    nw_gl_colour_reset();
    bool ok = true;
#define NW_GL_LOAD(ret, name, params)                                                                        \
    nw_##name = (PFN_nw_##name)SDL_GL_GetProcAddress(#name);                                                 \
    if (!nw_##name) {                                                                                        \
        nw_log_error(NW_LOG_GL, "GL function %s is missing", #name);                                         \
        ok = false;                                                                                          \
    }
    NW_GL_FUNCTIONS(NW_GL_LOAD)
#undef NW_GL_LOAD
    return ok;
}

/* All colour programs receive the same output boundary. A physical material can call nw_hdr_output to
   identify an already-linear result; retail shaders otherwise decode their display-space result here. */
static const char colour_head[] =
    "uniform bool nw_hdr;\n"
    "uniform bool nw_hdr_texture;\n"
    "bool nw_hdr_written = false;\n"
    "vec3 nw_hdr_decode(vec3 c) { float m=max(max(c.r,c.g),max(c.b,1.0)); return "
    "pow(max(c/m,vec3(0)),vec3(2.2))*m; }\n"
    "vec3 nw_hdr_encode(vec3 c) { float m=max(max(c.r,c.g),max(c.b,1.0)); return "
    "pow(max(c/m,vec3(0)),vec3(1.0/2.2))*m; }\n"
    "vec3 nw_hdr_output(vec3 c) { nw_hdr_written=true; return c; }\n"
    "vec4 nw_hdr_sample(vec4 c) { if(nw_hdr_texture) c.rgb=nw_hdr_encode(c.rgb); return c; }\n"
    /* The fog a draw takes by its own depth (nw_gl_fog): the scene behind it has its fog already. */
    "uniform vec4 nw_fog;\n"      /* linear colour; opacity, 0: none */
    "uniform vec4 nw_fog_ramp;\n" /* near, far, the frame's depth: z scale, z offset */
    "uniform vec4 nw_fog_how;\n"  /* model (1 cosine, 2 exponential, 3 the game's cosine), density, the clear's floor and cut (0: none) */
    "uniform mat4 nw_fog_inv;\n"  /* exponential: clip space to the world */
    "uniform vec4 nw_fog_view;\n" /* exponential: the view in the target, x y width height */
    "uniform int nw_fog_kind;\n"  /* how this draw blends: 0 no fog, 1 over, 2 added, 3 by its alpha alone */
    "float nw_fog_amount() {\n"
    "  if (nw_fog.a <= 0.0) return 0.0;\n"
    "  float d = gl_FragCoord.z, a;\n"
    "  if (nw_fog_how.x == 2.0) {\n"
    "    vec4 at = nw_fog_inv * vec4((gl_FragCoord.xy - nw_fog_view.xy) / nw_fog_view.zw * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);\n"
    "    a = 1.0 - exp(-nw_fog_how.y * distance(at.xyz / at.w, nw_fog_inv[2].xyz / nw_fog_inv[2].w));\n"
    "  } else {\n"
    "    float z = nw_fog_ramp.z / max((1.0 - d) * 8388607.0 - nw_fog_ramp.w, 1e-6);\n"
    /* The game's own curve (3) and, on an 8-bit target, its steps: pcfog.frag.glsl's pc_fog_cosine, pc_fog_steps. */
    "    float q = clamp((z - nw_fog_ramp.x) / (nw_fog_ramp.y - nw_fog_ramp.x), 0.0, 1.0);\n"
    "    bool game = nw_fog_how.x == 3.0;\n"
    "    a = 0.5 * (1.0 - cos(3.14159265358979 * q));\n"
    "    if (game && !nw_hdr) a = floor(floor(a * 128.0 + 1.0 / 65536.0) * 510.0 / 256.0) / 255.0;\n"
    "    if (nw_fog_how.z > 0.0) {\n"
    "      if (a < 128.0 / 255.0 && z >= nw_fog_how.z) a = 128.0 / 255.0;\n"
    "      else if (a >= 128.0 / 255.0 && z <= nw_fog_how.w) a = 0.0;\n"
    "    }\n"
    "    if (game && !nw_hdr) {\n"
    "      float o = floor(nw_fog.a * 16384.0 / 255.0 + 1.0 / 64.0);\n"
    "      return min(floor(o * floor(a * 255.0 + 0.5) / 128.0 + 1.0 / 1024.0), 255.0) / 128.0;\n"
    "    }\n"
    "  }\n"
    "  return nw_fog.a * a;\n"
    "}\n"
    "vec3 nw_fog_colour() { return nw_hdr ? nw_fog.rgb : nw_hdr_encode(nw_fog.rgb); }\n"
    /* A colour read from the scene behind this fragment, in the target's own space, as it was before the fog
       between here and the eye: the fragment's own fog gives it back. */
    "vec3 nw_fog_behind(vec3 c) {\n"
    "  if (nw_fog_kind == 0) return c;\n"
    "  float t = 1.0 - nw_fog_amount();\n"
    "  if (t >= 1.0) return c;\n"
    "  vec3 f = nw_fog_colour();\n"
    "  c = max(f + (c - f) / max(t, 1.0 / 64.0), vec3(0.0));\n"
    "  return nw_hdr ? c : min(c, vec3(1.0));\n"
    "}\n"
    "vec4 nw_fog_over(vec4 c) {\n"
    "  if (nw_fog_kind == 0 || nw_fog_kind == 4 || nw_fog.a <= 0.0) return c;\n"
    "  float a = nw_fog_amount();\n"
    /* Only its alpha weighs what is behind, which has its fog on it: what the weighing takes of that fog is the
       colour the blend adds (nw_gl_fog_draw). Behind kept by one less the alpha (3), or by the alpha (5). */
    "  if (nw_fog_kind == 3) { c.rgb = nw_fog_colour() * (a * min(c.a, 1.0)); return c; }\n"
    "  if (nw_fog_kind == 5) { c.rgb = nw_fog_colour() * (a * (1.0 - min(c.a, 1.0))); return c; }\n"
    /* The fog alone, for a blend that keeps the larger (nw_gl_fog_floor). */
    "  if (nw_fog_kind == 6) { c.rgb = nw_fog_colour() * a; return c; }\n"
    "  if (a <= 0.0) return c;\n"
    "  if (!nw_hdr) c.rgb = clamp(c.rgb, vec3(0.0), vec3(1.0));\n"
    "  if (nw_fog_kind == 1) c.rgb = mix(c.rgb, nw_fog_colour(), a);\n"
    "  else c.rgb *= 1.0 - a;\n"
    "  return c;\n"
    "}\n"
    "#define main nw_colour_material\n";
static bool colour_linear;
static struct {
    GLuint program;
    GLint linear, texture, bound_linear, bound_texture;
    GLint fog, fog_ramp, fog_how, fog_inv, fog_view, fog_kind;
    uint32_t bound_fog; /* the fog's state it holds: 0 none */
    int bound_kind;
} colour_programs[1024];
static NwGlFog colour_fog;
static uint32_t colour_fog_state, colour_fog_states; /* 0: no fog; else which nw_gl_fog set it */
static size_t colour_current;
/* A draw that takes colour from what is behind: its blend's equation, and what nw_gl_fog_floor changed. */
static struct {
    bool wanted, on, lequal;
    GLenum op;
} colour_floor;

void nw_gl_colour_reset(void)
{
    SDL_memset(colour_programs, 0, sizeof(colour_programs));
    colour_linear = false;
    colour_fog_state = 0;
    colour_current = 0;
    SDL_memset(&colour_floor, 0, sizeof(colour_floor));
}

bool nw_gl_colour_is_linear(void) { return colour_linear; }
void nw_gl_colour_linear(bool linear) { colour_linear = linear; }

void nw_gl_colour_use(GLuint program)
{
    nw_gl_fog_floor(false);
    colour_floor.wanted = false;
    glUseProgram(program);
    if (!program)
        return;
    /* GL names are reused only after deletion. Locate when first encountered; -1 is valid for depth programs.
     */
    size_t i = program % SDL_arraysize(colour_programs);
    if (colour_programs[i].program != program) {
        colour_programs[i].program = program;
        colour_programs[i].linear = glGetUniformLocation(program, "nw_hdr");
        colour_programs[i].texture = glGetUniformLocation(program, "nw_hdr_texture");
        colour_programs[i].bound_linear = colour_programs[i].bound_texture = -1;
        colour_programs[i].fog = glGetUniformLocation(program, "nw_fog");
        colour_programs[i].fog_ramp = glGetUniformLocation(program, "nw_fog_ramp");
        colour_programs[i].fog_how = glGetUniformLocation(program, "nw_fog_how");
        colour_programs[i].fog_inv = glGetUniformLocation(program, "nw_fog_inv");
        colour_programs[i].fog_view = glGetUniformLocation(program, "nw_fog_view");
        colour_programs[i].fog_kind = glGetUniformLocation(program, "nw_fog_kind");
        colour_programs[i].bound_fog = 0;
        colour_programs[i].bound_kind = 0;
    }
    if (colour_programs[i].bound_linear != (int)colour_linear) {
        glUniform1i(colour_programs[i].linear, colour_linear);
        colour_programs[i].bound_linear = colour_linear;
    }
    colour_current = i;
    /* A program takes the fog only where its draw says how it blends (nw_gl_fog_kind): bound, it has none. */
    if (colour_programs[i].bound_kind != 0) {
        glUniform1i(colour_programs[i].fog_kind, 0);
        colour_programs[i].bound_kind = 0;
    }
}

void nw_gl_fog(const NwGlFog *fog)
{
    if (!fog || !(fog->opacity > 0.0f)) {
        colour_fog_state = 0;
        return;
    }
    colour_fog = *fog;
    colour_fog_state = ++colour_fog_states ? colour_fog_states : ++colour_fog_states;
}

bool nw_gl_fog_on(void) { return colour_fog_state != 0; }

void nw_gl_fog_kind(NwGlFogKind kind)
{
    const size_t i = colour_current;
    if (colour_programs[i].fog_kind < 0) {
        return;
    }
    if (!colour_fog_state) {
        kind = NW_GL_FOG_NONE;
    }
    if (kind != NW_GL_FOG_NONE && colour_programs[i].bound_fog != colour_fog_state) {
        const NwGlFog *f = &colour_fog;
        glUniform4f(colour_programs[i].fog, f->colour[0], f->colour[1], f->colour[2], f->opacity);
        glUniform4f(colour_programs[i].fog_ramp, f->near, f->far, f->zscale, f->zoffset);
        glUniform4f(colour_programs[i].fog_how, (float)f->model, f->density, f->clear ? f->floor_from : 0.0f,
                    f->clear ? f->cut_to : 0.0f);
        glUniformMatrix4fv(colour_programs[i].fog_inv, 1, GL_FALSE, f->inv);
        glUniform4fv(colour_programs[i].fog_view, 1, f->view);
        colour_programs[i].bound_fog = colour_fog_state;
    }
    if (colour_programs[i].bound_kind != (int)kind) {
        glUniform1i(colour_programs[i].fog_kind, (int)kind);
        colour_programs[i].bound_kind = (int)kind;
    }
}

void nw_gl_colour_source(GLuint shader, GLenum type, GLsizei count, const GLchar *const *parts,
                         const GLint *lengths)
{
    if (type != GL_FRAGMENT_SHADER) {
        glShaderSource(shader, count, parts, lengths);
        return;
    }
    size_t size = 0;
    for (int i = 0; i < count; i++)
        size += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : SDL_strlen(parts[i]);
    char *text = SDL_malloc(size + 1), *at = text;
    if (!text)
        return;
    for (int i = 0; i < count; i++) {
        size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : SDL_strlen(parts[i]);
        SDL_memcpy(at, parts[i], n);
        at += n;
    }
    *at = 0;
    const char *output = SDL_strstr(text, "out vec4 o_col")    ? "o_col"
                         : SDL_strstr(text, "out vec4 colour") ? "colour"
                                                               : NULL;
    char *line = SDL_strchr(text, '\n');
    if (!output || !line) {
        glShaderSource(shader, 1, (const GLchar *const *)&text, NULL);
    } else {
        char tail[256];
        SDL_snprintf(tail, sizeof(tail),
                     "\n#undef main\nvoid main() { nw_colour_material(); if(nw_hdr && !nw_hdr_written) "
                     "%s.rgb=nw_hdr_decode(%s.rgb); if(nw_fog_kind != 0) %s=nw_fog_over(%s); }\n",
                     output, output, output, output);
        const GLchar *all[] = {text, colour_head, line + 1, tail};
        GLint sizes[] = {(GLint)(line + 1 - text), -1, -1, -1};
        glShaderSource(shader, 4, all, sizes);
    }
    SDL_free(text);
}

void nw_gl_colour_delete(GLuint program)
{
    size_t i = program % SDL_arraysize(colour_programs);
    if (colour_programs[i].program == program)
        colour_programs[i].program = 0;
    glDeleteProgram(program);
}
void nw_gl_colour_texture(GLuint program, bool linear)
{
    size_t i = program % SDL_arraysize(colour_programs);
    if (colour_programs[i].bound_texture != (int)linear) {
        glUniform1i(colour_programs[i].texture, linear);
        colour_programs[i].bound_texture = linear;
    }
}

void nw_gl_fog_draw(NwGlFogKind kind, GLenum op, GLenum dst)
{
    nw_gl_fog_floor(false);
    nw_gl_fog_kind(kind);
    if ((kind == NW_GL_FOG_ALPHA || kind == NW_GL_FOG_WEIGHT) && colour_fog_state) {
        glBlendFuncSeparate(GL_ONE, dst, GL_ONE, GL_ZERO);
    }
    /* A target of radiance keeps what a subtraction takes past nothing, with the fog or without: no floor there. */
    colour_floor.wanted = kind == NW_GL_FOG_ADDED && op == GL_FUNC_REVERSE_SUBTRACT && colour_fog_state &&
                          !colour_linear && colour_programs[colour_current].fog_kind >= 0;
    colour_floor.op = op;
}

bool nw_gl_fog_floor_wanted(void) { return colour_floor.wanted; }

void nw_gl_fog_floor(bool on)
{
    if (on == colour_floor.on || (on && !colour_floor.wanted)) {
        return;
    }
    colour_floor.on = on;
    if (on) {
        /* The pass before wrote its depth: under a test that wants nearer, the same pixels now stand equal. */
        GLint func = 0, mask = 0;
        glGetIntegerv(GL_DEPTH_FUNC, &func);
        glGetIntegerv(GL_DEPTH_WRITEMASK, &mask);
        colour_floor.lequal = func == GL_LESS && mask;
        if (colour_floor.lequal) {
            glDepthFunc(GL_LEQUAL);
        }
        glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
        nw_gl_fog_kind(NW_GL_FOG_FLOOR);
    } else {
        if (colour_floor.lequal) {
            glDepthFunc(GL_LESS);
        }
        glBlendEquationSeparate(colour_floor.op, GL_FUNC_ADD);
        nw_gl_fog_kind(NW_GL_FOG_ADDED);
    }
}
