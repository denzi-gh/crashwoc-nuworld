/* Exercise normal maps, water refraction/reflection and HDR scene composition on a GPU.
   Stored tangents and UV derivatives must agree, including
   mirrored UVs; degenerate UVs must retain the surface normal. No game data. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include "gfx/gl.h"
#include "gfx/scenetexture.h"
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#endif

static GLuint shader(GLenum type, const char *const *parts, int count)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, count, parts, NULL);
    glCompileShader(s);
    GLint ok;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        exit(1);
    }
    return s;
}

/* This exercises the production colour boundary and final display shader, rather than a copy of the
   renderer's maths. Bright radiance must survive storage, mixed retail/physical materials must blend in
   linear light, and the final pass must preserve alpha while UI remains in display space. */
static int hdr_composition(const char *display_path)
{
    const char *vert =
        "#version 330 core\nout vec2 v_pos; void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); "
        "v_pos=vec2(0.5); gl_Position=vec4(p*2.0-1.0,0,1); }\n";
    const char *slash = strrchr(display_path, '/');
    if (!slash)
        slash = strrchr(display_path, '\\');
    char *tone_path = NULL;
    if (!slash ||
        SDL_asprintf(&tone_path, "%.*spctone.glsl", (int)(slash - display_path + 1), display_path) < 0)
        return 1;
    char *tone = SDL_LoadFile(tone_path, NULL);
    SDL_free(tone_path);
    if (!tone)
        return 1;
    const char *frag[] = {
        "#version 330 core\n", tone,
        "uniform vec4 value; uniform bool physical; uniform bool untextured; out vec4 o_col; void "
        "main() { o_col=vec4(untextured ? nw_hdr_output(pc_scene_colour_in(value.rgb,false)) : "
        "physical ? nw_hdr_output(value.rgb) : value.rgb,value.a); }\n"};
    GLuint v = shader(GL_VERTEX_SHADER, &vert, 1), f = glCreateShader(GL_FRAGMENT_SHADER);
    nw_gl_colour_source(f, GL_FRAGMENT_SHADER, 3, frag, NULL);
    SDL_free(tone);
    glCompileShader(f);
    GLint ok = 0;
    glGetShaderiv(f, GL_COMPILE_STATUS, &ok);
    if (!ok)
        return 1;
    GLuint material = glCreateProgram();
    glAttachShader(material, v);
    glAttachShader(material, f);
    glLinkProgram(material);
    glGetProgramiv(material, GL_LINK_STATUS, &ok);
    if (!ok)
        return 1;
    char *display = SDL_LoadFile(display_path, NULL);
    if (!display)
        return 1;
    const char *parts[] = {"#version 330 core\n", display};
    GLuint d = shader(GL_FRAGMENT_SHADER, parts, 2), final = glCreateProgram();
    glAttachShader(final, v);
    glAttachShader(final, d);
    glLinkProgram(final);
    glGetProgramiv(final, GL_LINK_STATUS, &ok);
    if (!ok)
        return 1;
    GLuint textures[2], fbos[2], ms = 0, col = 0;
    glGenTextures(2, textures);
    glGenFramebuffers(2, fbos);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, i ? GL_RGBA8 : GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, fbos[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            return 1;
    }
    glGenFramebuffers(1, &ms);
    glGenRenderbuffers(1, &col);
    glBindFramebuffer(GL_FRAMEBUFFER, ms);
    glBindRenderbuffer(GL_RENDERBUFFER, col);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA16F, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, col);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return 1;
    glViewport(0, 0, 1, 1);
    /* Regression: the TV's blue, untextured background uses PS2 colour bytes /128.
       A blue byte above 128 is still below display white, not HDR light intensity. */
    glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
    glDisable(GL_BLEND);
    nw_gl_colour_linear(true);
    nw_gl_colour_use(material);
    glUniform1i(glGetUniformLocation(material, "untextured"), 1);
    glUniform4f(glGetUniformLocation(material, "value"), 111.0f / 128, 114.0f / 128, 225.0f / 128, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    float legacy[4];
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, legacy);
    const float bytes[3] = {111, 114, 225};
    for (int c = 0; c < 3; c++)
        if (fabsf(legacy[c] - powf(bytes[c] / 255, 2.2f)) > 0.001f) {
            fprintf(stderr, "untextured PS2 colour c=%d: %.6f != %.6f\n", c, legacy[c],
                    powf(bytes[c] / 255, 2.2f));
            return 1;
        }
    glUniform1i(glGetUniformLocation(material, "untextured"), 0);
    puts("gsp-maps-gl: untextured PS2 colour normalization passed");
    float encoded = powf(0.5f, 2.2f);
    float expected[3] = {(4 + encoded) * 0.5f, (1 + encoded) * 0.5f, (0.25f + encoded) * 0.5f};
    for (int samples = 0; samples < 2; samples++) {
        glBindFramebuffer(GL_FRAMEBUFFER, samples ? ms : fbos[0]);
        nw_gl_colour_linear(true);
        nw_gl_colour_use(material);
        glDisable(GL_BLEND);
        glUniform1i(glGetUniformLocation(material, "physical"), 1);
        glUniform4f(glGetUniformLocation(material, "value"), 4, 1, 0.25f, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        glUniform1i(glGetUniformLocation(material, "physical"), 0);
        glUniform4f(glGetUniformLocation(material, "value"), 0.5f, 0.5f, 0.5f, 0.5f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);
        if (samples) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, ms);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbos[0]);
            glBlitFramebuffer(0, 0, 1, 1, 0, 0, 1, 1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbos[0]);
        float linear[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, linear);
        for (int c = 0; c < 3; c++)
            if (fabsf(linear[c] - expected[c]) > 0.004f) {
                fprintf(stderr, "HDR radiance/blend: samples=%d c=%d %.5f != %.5f\n", samples, c, linear[c],
                        expected[c]);
                return 1;
            }
        if (fabsf(linear[3] - 0.5f) > 0.001f)
            return 1;
        glBindFramebuffer(GL_FRAMEBUFFER, fbos[1]);
        glBindTexture(GL_TEXTURE_2D, textures[0]);
        glUseProgram(final);
        glUniform1i(glGetUniformLocation(final, "u_surf"), 0);
        glUniform4f(glGetUniformLocation(final, "u_rect"), 0, 0, 1, 1);
        glUniform4f(glGetUniformLocation(final, "u_tone"), 1, 2, 0.6f, 0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t pixel[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        float peak = expected[0] * 2, mapped = 0.6f + 0.4f * (1 - expf(-(peak - 0.6f) / 0.4f));
        for (int c = 0; c < 3; c++)
            if (abs((int)pixel[c] - (int)lroundf(255 * powf(expected[c] * 2 * mapped / peak, 1 / 2.2f))) > 1)
                return 1;
        if (abs((int)pixel[3] - 128) > 1)
            return 1;
        nw_gl_colour_linear(false);
        nw_gl_colour_use(material);
        glUniform1i(glGetUniformLocation(material, "physical"), 0);
        glUniform4f(glGetUniformLocation(material, "value"), 0.2f, 0.4f, 0.6f, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        if (abs((int)pixel[0] - 51) > 1 || abs((int)pixel[1] - 102) > 1 || abs((int)pixel[2] - 153) > 1)
            return 1;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(2, fbos);
    glDeleteFramebuffers(1, &ms);
    glDeleteRenderbuffers(1, &col);
    glDeleteTextures(2, textures);
    nw_gl_colour_delete(material);
    glDeleteProgram(final);
    glDeleteShader(v);
    glDeleteShader(f);
    glDeleteShader(d);
    SDL_free(display);
    if (glGetError())
        return 1;
    puts("gsp-maps-gl: HDR radiance, linear blending, final tone, alpha and UI passed (1x/4x MSAA)");
    return 0;
}

/* A displaced colour lookup must not bring an above-water silhouette into the river. Use an inclined
   water plane: the object is behind the water at the destination pixel, but in front of it at the
   sampled pixel. Also exercise the bilinear footprint, near-contact displacement, the foreground recheck
   after shortening a lookup, and the intentional thin-bed displacement. */
static int compressed_textures(void)
{
    int native_formats=0;
    for (int format=10;format<=12;format++) for (int cube=0;cube<2;cube++) {
        uint8_t bytes[4096];size_t used=0;unsigned random=731;int block_index=0;
        unsigned width=cube ? 8:7,height=cube ? 8:13,levels=4;
        for (unsigned l=0,w=width,h=height;l<levels;l++,w=w>1 ? w/2:1,h=h>1 ? h/2:1) {
            unsigned blocks=((w+3)/4)*((h+3)/4)*(cube ? 6:1);
            for (unsigned b=0;b<blocks;b++,block_index++) {
                unsigned length=format==10 ? 8:16;
                for (unsigned j=0;j<length;j++) { random=random*1664525u+1013904223u;bytes[used+j]=(uint8_t)(random>>24); }
                if (format==12) { /* Exercise all eight BC7 modes, including partitions, rotations and alpha. */
                    unsigned mode=(unsigned)block_index%8;
                    bytes[used]=(uint8_t)((bytes[used] & (0xffu<<(mode+1))) | (1u<<mode));
                }
                used+=length;
            }
        }
        NUGSCNPCTEXTURE_s source={.width=width,.height=height,.levels=(uint8_t)levels,
            .format=(uint8_t)format,.flags=(uint8_t)(cube ? NUGSCNPC_TEX_CUBE:0),.alpha_scale=2,.data=bytes,.size=(uint32_t)used};
        glActiveTexture(GL_TEXTURE0);
        GLuint native=nw_scenetexture_upload(&source,false),fallback=nw_scenetexture_upload(&source,true);
        if (!native || !fallback) return 1;
        GLenum target=cube ? GL_TEXTURE_CUBE_MAP:GL_TEXTURE_2D;
        for (unsigned l=0,w=width,h=height;l<levels;l++,w=w>1 ? w/2:1,h=h>1 ? h/2:1) for (int f=0;f<(cube ? 6:1);f++) {
            uint8_t a[1024],b[1024];GLint compressed=0,expanded=0;
            GLenum face=cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X+f:GL_TEXTURE_2D;
            glBindTexture(target,native);glGetTexImage(face,(GLint)l,GL_RGBA,GL_UNSIGNED_BYTE,a);
            glGetTexLevelParameteriv(face,(GLint)l,0x86A1,&compressed);
            glBindTexture(target,fallback);glGetTexImage(face,(GLint)l,GL_RGBA,GL_UNSIGNED_BYTE,b);
            glGetTexLevelParameteriv(face,(GLint)l,0x86A1,&expanded);
            if (expanded || glGetError()) return 1;
            if (!cube && !l && !f && compressed) native_formats++;
            for (unsigned j=0;j<w*h*4;j++) if (abs((int)a[j]-b[j])>1) {
                fprintf(stderr,"BC%d GPU/fallback mismatch mip %u face %d byte %u: %u != %u\n",
                        format==10 ? 1:format==11 ? 3:7,l,f,j,a[j],b[j]);return 1;
            }
        }
        glDeleteTextures(1,&native);glDeleteTextures(1,&fallback);
    }
    printf("gsp-maps-gl: BC1/BC3/BC7 native/fallback, NPOT mips and cubemap faces passed (%d native formats)\n",native_formats);
    return 0;
}

static int environment_lighting(const char *path)
{
    const char *slash=strrchr(path,'/'); if (!slash) slash=strrchr(path,'\\');
    char *file=NULL;
    if (!slash || SDL_asprintf(&file,"%.*spcworld.glsl",(int)(slash-path+1),path)<0) return 1;
    char *source=SDL_LoadFile(file,NULL); SDL_free(file);
    char *ibl=source ? strstr(source,"uniform samplerCube u_ibl_map;") : NULL;
    char *end=ibl ? strstr(ibl,"\nfloat pc_world_falloff(") : NULL;
    if (!end) return 1;
    *end=0;
    const char *vert="#version 330 core\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2-1,0,1); }";
    const char *frag[]={"#version 330 core\nconst bool nw_hdr=true; vec3 pc_decode(vec3 c){return c;} "
        "vec3 pc_linear_in(vec3 c){return c;} uniform vec3 material, point; uniform float ao; out vec4 colour;\n",
        ibl,"void main(){vec3 weight;colour=vec4(pc_environment_specular(point,vec3(0,0,1),vec3(0,0,1),"
        "vec3(0.8,0.3,0.1),material.x,material.y,ao,weight),1);}"};
    GLuint v=shader(GL_VERTEX_SHADER,&vert,1), f=shader(GL_FRAGMENT_SHADER,frag,3), program=glCreateProgram();
    glAttachShader(program,v);glAttachShader(program,f);glLinkProgram(program);
    GLint linked;glGetProgramiv(program,GL_LINK_STATUS,&linked);if(!linked) return 1;
    glUseProgram(program);glUniform1i(glGetUniformLocation(program,"u_ibl_map"),0);
    GLuint cube,target,fbo;glGenTextures(1,&cube);glBindTexture(GL_TEXTURE_CUBE_MAP,cube);
    glUniform1i(glGetUniformLocation(program,"u_probe_map0"),1);
    glUniform1i(glGetUniformLocation(program,"u_probe_map1"),2);
    for (int level=0;level<2;level++) for (int face=0;face<6;face++) {
        float pixels[16];int n=level ? 1:4;
        for(int p=0;p<n;p++) for(int c=0;c<4;c++)
            pixels[p*4+c]=c==3 ? 1.0f : level ? 0.25f : face==4 ? (float[]){4,1,0.25f}[c] :
                face==0 ? (float[]){0.25f,4,1}[c] : 0.1f;
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+face,level,GL_RGBA16F,level?1:2,level?1:2,0,GL_RGBA,GL_FLOAT,pixels);
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MAX_LEVEL,1);
    glGenTextures(1,&target);glBindTexture(GL_TEXTURE_2D,target);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,1,1,0,GL_RGBA,GL_FLOAT,NULL);
    glGenFramebuffers(1,&fbo);glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return 1;
    glViewport(0,0,1,1);
    float result[6][4];
    for(int test=0;test<6;test++) {
        glUniform3fv(glGetUniformLocation(program,"material"),1,(float[]){test==2?1.0f:0.0f,test==1?0.0f:1.0f,0});
        glUniform1f(glGetUniformLocation(program,"ao"),test==3?0.0f:1.0f);
        glUniform4fv(glGetUniformLocation(program,"u_ibl_params"),1,(float[]){test==4?0.0f:1.0f,test==5?1.57079633f:0.0f,1,0});
        glDrawArrays(GL_TRIANGLES,0,3);glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,result[test]);
        for(int c=0;c<4;c++) if(!isfinite(result[test][c]) || result[test][c]<0) return 1;
    }
    if(result[0][0]<2.0f || result[0][0]<result[1][0]*5.0f || result[2][0]>result[0][0]*0.2f ||
       result[3][0]!=0 || result[4][0]!=0 || result[5][1]<result[5][0]*3.0f) {
        fprintf(stderr,"gsp-maps-gl: IBL response failed: metal %g, dielectric %g, rough %g, rotated %g %g\n",
                result[0][0],result[1][0],result[2][0],result[5][0],result[5][1]);return 1;
    }
    for (int unit=1;unit<=2;unit++) { glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_CUBE_MAP,cube); }
    glActiveTexture(GL_TEXTURE0);
    glUniform4fv(glGetUniformLocation(program,"u_ibl_params"),1,(float[]){1,0,1,0});
    glUniform3fv(glGetUniformLocation(program,"material"),1,(float[]){0,1,0});
    glUniform4fv(glGetUniformLocation(program,"u_probe_min[0]"),2,(float[]){-2,-2,-1,0.2f,-2,-2,-1,0.2f});
    glUniform4fv(glGetUniformLocation(program,"u_probe_max[0]"),2,(float[]){2,2,1,1,2,2,1,0});
    glUniform4fv(glGetUniformLocation(program,"u_probe_capture[0]"),2,(float[]){0,0,0,0,0,0,0,1.57079633f});
    glUniform2fv(glGetUniformLocation(program,"u_probe_lod"),1,(float[]){1,1});
    float local[6][4];
    for (int i=0;i<6;i++) {
        glUniform1f(glGetUniformLocation(program,"ao"),1);
        glUniform3fv(glGetUniformLocation(program,"point"),1,(float[]){i==0 ? 0:i==1 ? 1.5f:i==2 ? 3:i==3 ? 1.95f:0,0,0});
        if (i==4) glUniform4fv(glGetUniformLocation(program,"u_probe_max[0]"),2,(float[]){2,2,1,1,2,2,1,1});
        if (i==5) glUniform4fv(glGetUniformLocation(program,"u_ibl_params"),1,(float[]){0,0,1,0});
        glDrawArrays(GL_TRIANGLES,0,3);glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,local[i]);
    }
    if (fabsf(local[0][0]-result[0][0])>0.01f || local[1][1]<local[1][0]*3 ||
        fabsf(local[2][0]-result[0][0])>0.01f || !(local[3][0]>local[1][0] && local[3][0]<local[0][0]) ||
        local[4][1]<0.3f || local[4][0]>local[0][0] || fabsf(local[5][0]-local[4][0])>0.01f) {
        fprintf(stderr,"local probes: parallax/blend/overlap/local-only response failed\n");return 1;
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0);glViewport(0,0,32,32);
    glDeleteFramebuffers(1,&fbo);glDeleteTextures(1,&target);glDeleteTextures(1,&cube);
    glDeleteProgram(program);glDeleteShader(v);glDeleteShader(f);SDL_free(source);
    if(glGetError()) return 1;
    puts("gsp-maps-gl: specular IBL, local box parallax, edge fade, overlapping probes and local-only HDR passed");
    return 0;
}

static int water_refraction(const char *path)
{
    char *source = SDL_LoadFile(path, NULL);
    char *depth = source ? strstr(source, "float scene_w(") : NULL;
    char *depth_end = depth ? strstr(depth, "\n/* SSR") : NULL;
    char *refraction = source ? strstr(source, "vec2 water_refraction(") : NULL;
    char *end = refraction ? strstr(refraction, "\nvec2 water_drift(") : NULL;
    if (!depth_end || !end)
        return 1;
    *depth_end = *end = 0;
    const char *vert = "#version 330 core\nvoid main() { vec2 p=vec2((gl_VertexID<<1)&2,"
                       "gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0,1); }\n";
    const char *frag[] = {
        "#version 330 core\nuniform sampler2D u_depth, u_tex; uniform vec4 u_depthab; "
        "uniform vec2 sample_uv; uniform vec3 plane; uniform float thin; const float v_w=5.0; "
        "const float SHORE=0.35; out vec4 colour;\n",
        depth, refraction,
        "void main() { colour=texture(u_tex,water_refraction(vec2(0.5),sample_uv,plane,thin)); }\n"};
    GLuint v = shader(GL_VERTEX_SHADER, &vert, 1), f = shader(GL_FRAGMENT_SHADER, frag, 4);
    GLuint program = glCreateProgram();
    glAttachShader(program, v);
    glAttachShader(program, f);
    glLinkProgram(program);
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
        return 1;
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "u_tex"), 0);
    glUniform1i(glGetUniformLocation(program, "u_depth"), 1);
    glUniform4fv(glGetUniformLocation(program, "u_depthab"), 1, (const float[]){1, -2, 0, 0});
    GLuint textures[2];
    glGenTextures(2, textures);
    const uint8_t river[4] = {20, 70, 120, 255}, object[4] = {240, 90, 20, 255};
    const struct {
        float u, v, dx, dy, distance;
        int x, y;
        bool submerged;
        float thin;
        bool blocker;
    } cases[] = {
        {0.75f, 0.75f, 0, -0.4f, 8, 23, 23, false, 0, false},
        {0.25f, 0.25f, 0,  0.4f, 8,  7,  7, false, 0, false},
        {0.75f, 0.75f, -0.4f, 0, 8, 23, 23, false, 0, false},
        {0.25f, 0.25f,  0.4f, 0, 8,  7,  7, false, 0, false},
        {0.75f, 0.75f, 0, -0.4f, 12, 23, 23, true, 0, false},
        {0.75f, 0.75f, 0, 0, 4, 23, 23, false, 0, false},
        {0.75f, 0.75f, 0, 0, 12, 23, 23, true, 0, false},
        {22.75f/32, 0.75f, 0, -0.4f, 8, 23, 23, false, 0, false},
        {0.75f, 0.75f, 0, 0, 5.05f, 23, 23, false, 0, false},
        {0.75f, 0.75f, 0, 0, 5.05f, 23, 23, true, 1, false},
        {0.75f, 0.75f, 0, 0, 5.05f, 23, 23, false, 0, true},
    };
    for (unsigned k = 0; k < SDL_arraysize(cases); k++) {
        uint8_t colour[32*32*4];
        float depths[32*32];
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) {
                bool actor = x >= cases[k].x && x < cases[k].x+2 &&
                             y >= cases[k].y && y < cases[k].y+2;
                memcpy(colour+(y*32+x)*4, actor ? object : river, 4);
                depths[y*32+x] = 1.0f-1.0f/(actor ? cases[k].distance : 20.0f);
                if (cases[k].blocker && x == 17 && y == 17) {
                    memcpy(colour+(y*32+x)*4, object, 4);
                    depths[y*32+x] = 1.0f-1.0f/4.0f;
                }
            }
        for (int i = 0; i < 2; i++) {
            glActiveTexture(GL_TEXTURE0+i);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, i ? GL_DEPTH_COMPONENT24 : GL_RGBA8, 32, 32, 0,
                         i ? GL_DEPTH_COMPONENT : GL_RGBA, i ? GL_FLOAT : GL_UNSIGNED_BYTE,
                         i ? (void *)depths : (void *)colour);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i ? GL_NEAREST : GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, i ? GL_NEAREST : GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glUniform2fv(glGetUniformLocation(program, "sample_uv"), 1, (const float[]){cases[k].u, cases[k].v});
        glUniform3fv(glGetUniformLocation(program, "plane"), 1, (const float[]){0.2f, cases[k].dx, cases[k].dy});
        glUniform1f(glGetUniformLocation(program, "thin"), cases[k].thin);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t pixel[4];
        glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        const uint8_t *expected = cases[k].submerged ? object : river;
        for (int c = 0; c < 4; c++)
            if (abs((int)pixel[c] - expected[c]) > 1) {
                fprintf(stderr, "gsp-maps-gl: water refraction case %u channel %d: %u, expected %u\n",
                        k, c, pixel[c], expected[c]);
                return 1;
            }
    }
    glActiveTexture(GL_TEXTURE0);
    glDeleteTextures(2, textures);
    glDeleteProgram(program);
    glDeleteShader(v);
    glDeleteShader(f);
    SDL_free(source);
    if (glGetError())
        return 1;
    puts("gsp-maps-gl: water foreground rejection, submerged refraction, contacts and thin beds passed");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    char *source = SDL_LoadFile(argv[1], NULL);
    char *frame = source ? strstr(source, "mat3 map_frame(") : NULL;
    char *end = frame ? strstr(frame, "\nbool passes(") : NULL;
    if (!end) {
        fprintf(stderr, "normal-map frame not found in %s\n", argv[1]);
        return 1;
    }
    *end = 0;
    if (!SDL_Init(SDL_INIT_VIDEO))
        return 77;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *window = SDL_CreateWindow("GSP map test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if (!context || !nw_gl_load()) {
        fprintf(stderr, "gsp-maps-gl skipped: %s\n", SDL_GetError());
        SDL_free(source);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 77;
    }
    printf("gsp-maps-gl: %s (%s)\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    const char *vert = "#version 330 core\n"
                       "uniform vec2 signs; out vec3 v_world; out vec4 v_wtan; out vec2 uv;\n"
                       "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;\n"
                       "gl_Position = vec4(p,0,1); v_world = vec3(p,0); uv = p * signs;\n"
                       "v_wtan = vec4(signs.x,0,0,signs.x * signs.y); }\n";
    const char *frag[] = {
        "#version 330 core\nuniform ivec4 u_maps; in vec3 v_world; in vec4 v_wtan; in vec2 uv; out vec4 "
        "colour;\n",
        frame,
        "void main() { vec3 m = normalize(vec3(0.3,0.6,0.74));\n"
        "vec3 n = normalize(map_frame(vec3(0,0,1),uv) * m); colour = vec4(n * 0.5 + 0.5,1); }\n"};
    GLuint vs = shader(GL_VERTEX_SHADER, &vert, 1), fs = shader(GL_FRAGMENT_SHADER, frag, 3);
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        fprintf(stderr, "gsp-maps-gl: link failed\n");
        return 1;
    }
    glUseProgram(program);
    GLuint vao;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 32, 32);
    GLint signs = glGetUniformLocation(program, "signs"), maps = glGetUniformLocation(program, "u_maps");
    unsigned cases = 0;
    for (int x = -1; x <= 1; x += 2)
        for (int y = -1; y <= 1; y += 2) {
            uint8_t pixels[2][4];
            glUniform2fv(signs, 1, (const float[]){(float)x, (float)y});
            for (int tangent = 0; tangent < 2; tangent++) {
                glUniform4i(maps, 1, 0, 0, tangent);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels[tangent]);
            }
            for (int c = 0; c < 3; c++)
                if (abs((int)pixels[0][c] - (int)pixels[1][c]) > 1) {
                    fprintf(stderr, "gsp-maps-gl: UV signs %d %d, channel %d: derivative %u, tangent %u\n", x,
                            y, c, pixels[0][c], pixels[1][c]);
                    return 1;
                }
            if ((pixels[0][1] > 128) != (y > 0)) {
                fprintf(stderr, "green channel reversed\n");
                return 1;
            }
            cases++;
        }
    uint8_t pixel[4];
    glUniform2fv(signs, 1, (const float[]){0, 0});
    glUniform4i(maps, 1, 0, 0, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    if (abs((int)pixel[0] - 128) > 1 || abs((int)pixel[1] - 128) > 1 || pixel[2] != 255 || glGetError()) {
        fprintf(stderr, "gsp-maps-gl: degenerate UV or GL failure\n");
        return 1;
    }
    printf("gsp-maps-gl: %u tangent/derivative comparisons and degenerate UV passed\n", cases);
    /* Compile the actual SSR marcher against a flat opaque depth wall. A valid crossing must read its
       colour; a ray away from it, an already occluded origin and a below-water ray must miss. */
    char *ssr = strstr(source, "vec4 water_ssr(");
    char *ssr_end = ssr ? strstr(ssr, "\nvec2 water_refraction(") : NULL;
    if (!ssr_end)
        return 1;
    *ssr_end = 0;
    const char *reflection[] = {
        "#version 330 core\nuniform mat4 u_lv; uniform sampler2D u_tex; uniform vec4 u_water_params;\n"
        "uniform vec3 origin, ray, face; out vec4 colour; float scene_w(vec2 uv) { return 2.0; }\n",
        ssr, "void main() { colour = water_ssr(origin,ray,face); }\n"};
    GLuint rs = shader(GL_FRAGMENT_SHADER, reflection, 3), rp = glCreateProgram();
    glAttachShader(rp, vs);
    glAttachShader(rp, rs);
    glLinkProgram(rp);
    glGetProgramiv(rp, GL_LINK_STATUS, &linked);
    if (!linked)
        return 1;
    glUseProgram(rp);
    const float projection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0};
    glUniformMatrix4fv(glGetUniformLocation(rp, "u_lv"), 1, GL_FALSE, projection);
    glUniform4fv(glGetUniformLocation(rp, "u_water_params"), 1, (const float[]){1, 1, 1, 0});
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const uint8_t expected[4] = {40, 80, 160, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, expected);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glUniform1i(glGetUniformLocation(rp, "u_tex"), 0);
    for (int test = 0; test < 4; test++) {
        bool hit = test == 1;
        glUniform3fv(glGetUniformLocation(rp, "origin"), 1, (const float[]){0, 0, test == 2 ? -2.05f : -1.0f});
        glUniform3fv(glGetUniformLocation(rp, "ray"), 1, (const float[]){0, 0, test == 0 ? 1.0f : -1.0f});
        glUniform3fv(glGetUniformLocation(rp, "face"), 1, (const float[]){0, 0, test == 3 ? 1.0f : -1.0f});
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        for (int c = 0; c < 4; c++)
            if (abs((int)pixel[c] - (hit ? expected[c] : 0)) > 1) {
                fprintf(stderr, "gsp-maps-gl: SSR case %d (%s) channel %d = %u\n", test,
                        hit ? "hit" : "miss", c, pixel[c]);
                return 1;
            }
    }
    if (glGetError())
        return 1;
    puts("gsp-maps-gl: production SSR hit, miss, occluded origin and below-water ray passed");
    /* A smooth camera/ray sweep over a continuous wall must not jump at coarse march-step boundaries. */
    uint8_t gradient[128*4];
    for (int i=0;i<128;i++) { gradient[i*4]=(uint8_t)(2*i+1);gradient[i*4+1]=64;gradient[i*4+2]=0;gradient[i*4+3]=255; }
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,128,1,0,GL_RGBA,GL_UNSIGNED_BYTE,gradient);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glUniform3fv(glGetUniformLocation(rp,"origin"),1,(float[]){0,0,-1});
    glUniform3fv(glGetUniformLocation(rp,"face"),1,(float[]){0,0,-1});
    int previous=-1,largest=0;
    float max_error=0;
    for(int i=0;i<=128;i++) {
        float x=-1.0f+(float)i/64.0f, length=sqrtf(x*x+1);
        glUniform3fv(glGetUniformLocation(rp,"ray"),1,(float[]){x/length,0,-1/length});
        glDrawArrays(GL_TRIANGLES,0,3);glReadPixels(16,16,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
        float expected=(0.5f+0.25f*x)*255;
        max_error=fmaxf(max_error,fabsf(pixel[0]-expected));
        if(fabsf(pixel[0]-expected)>3.0f || pixel[3]<254) {
            fprintf(stderr,"gsp-maps-gl: SSR sweep %d: red %u, expected %.2f, alpha %u\n",i,pixel[0],expected,pixel[3]);return 1;
        }
        if(previous>=0 && abs((int)pixel[0]-previous)>largest) largest=abs((int)pixel[0]-previous);
        previous=pixel[0];
    }
    if(largest>3) { fprintf(stderr,"gsp-maps-gl: SSR sweep discontinuity %d/255\n",largest);return 1; }
    printf("gsp-maps-gl: continuous SSR ray sweep passed (max error %.2f/255, max adjacent step %d/255)\n",max_error,largest);
    glDeleteTextures(1, &texture);
    glDeleteProgram(rp);
    glDeleteShader(rs);
    if (compressed_textures() || environment_lighting(argv[1]) || water_refraction(argv[1]))
        return 1;
    if (hdr_composition(argv[2]))
        return 1;
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    SDL_free(source);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
