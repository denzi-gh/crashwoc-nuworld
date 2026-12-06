#include "gfx/pcprog.h"

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "platform/log.h"

static char *pc_source(const char *name)
{
    const char *base = SDL_GetBasePath();
    char *path = NULL, *text = NULL;
    if (base && SDL_asprintf(&path, "%sshaders/%s", base, name) >= 0) {
        text = SDL_LoadFile(path, NULL);
    }
    if (!text) {
        nw_log_warn(NW_LOG_GFX, "pc shader %s: %s", path ? path : name, SDL_GetError());
    }
    SDL_free(path);
    return text;
}

/* The includes, named in one string apart by spaces, one after the other in a single text. */
static char *pc_includes(const char *names)
{
    char *all = SDL_strdup(""), *copy = SDL_strdup(names), *state = NULL;
    for (char *name = copy ? SDL_strtok_r(copy, " ", &state) : NULL; all && name;
         name = SDL_strtok_r(NULL, " ", &state)) {
        char *text = pc_source(name), *joined = NULL;
        if (!text || SDL_asprintf(&joined, "%s%s\n", all, text) < 0) {
            SDL_free(all);
            all = NULL;
        }
        SDL_free(text);
        if (all) {
            SDL_free(all);
            all = joined;
        }
    }
    SDL_free(copy);
    return all;
}

static GLuint pc_shader(GLenum type, const char *name, const char *include, bool skinned, bool colour)
{
    char *text = pc_source(name);
    char *extra = include ? pc_includes(include) : NULL;
    if (!text || (include && !extra)) {
        SDL_free(text);
        SDL_free(extra);
        return 0;
    }
    char head[64];
    SDL_snprintf(head, sizeof(head), "#version 330 core\n#define SKINNED %d\n", skinned);
    const GLchar *parts[] = {head, extra ? extra : "", text};
    GLuint s = glCreateShader(type);
    if (colour)
        nw_gl_colour_source(s, type, 3, parts, NULL);
    else
        glShaderSource(s, 3, parts, NULL);
    glCompileShader(s);
    SDL_free(text);
    SDL_free(extra);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        nw_log_warn(NW_LOG_GFX, "pc shader %s: %s", name, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static unsigned int program(const char *vs, const char *gs, const char *fs, const char *include, bool skinned,
                            bool colour)
{
    GLuint v = pc_shader(GL_VERTEX_SHADER, vs, NULL, skinned, colour);
    GLuint g = v && gs ? pc_shader(GL_GEOMETRY_SHADER, gs, NULL, skinned, colour) : 0;
    GLuint f = v && (g || !gs) ? pc_shader(GL_FRAGMENT_SHADER, fs, include, skinned, colour) : 0;
    if (!f) {
        glDeleteShader(v);
        glDeleteShader(g);
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, v);
    if (g) {
        glAttachShader(prog, g);
    }
    glAttachShader(prog, f);
    glLinkProgram(prog);
    glDeleteShader(v);
    glDeleteShader(g);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        nw_log_warn(NW_LOG_GFX, "pc program %s + %s: %s", vs, fs, log);
        nw_gl_colour_delete(prog);
        return 0;
    }
    return prog;
}

unsigned int nw_pc_program(const char *vs, const char *fs, const char *include, bool skinned)
{
    return program(vs, NULL, fs, include, skinned, true);
}
unsigned int nw_pc_program_raw(const char *vs, const char *fs) { return program(vs, NULL, fs, NULL, false, false); }
unsigned int nw_pc_program_layers(const char *vs, const char *gs, const char *fs)
{
    return program(vs, gs, fs, NULL, false, false);
}
