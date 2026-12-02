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
    for (char *name = copy ? SDL_strtok_r(copy, " ", &state) : NULL; all && name; name = SDL_strtok_r(NULL, " ", &state)) {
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

static GLuint pc_shader(GLenum type, const char *name, const char *include, bool skinned)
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
    const GLchar *parts[] = { head, extra ? extra : "", text };
    GLuint s = glCreateShader(type);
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

unsigned int nw_pc_program(const char *vs, const char *fs, const char *include, bool skinned)
{
    GLuint v = pc_shader(GL_VERTEX_SHADER, vs, NULL, skinned);
    GLuint f = v ? pc_shader(GL_FRAGMENT_SHADER, fs, include, skinned) : 0;
    if (!f) {
        glDeleteShader(v);
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, v);
    glAttachShader(prog, f);
    glLinkProgram(prog);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        nw_log_warn(NW_LOG_GFX, "pc program %s + %s: %s", vs, fs, log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}
