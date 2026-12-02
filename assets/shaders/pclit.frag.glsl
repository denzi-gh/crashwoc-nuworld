/* NuWorld's lit objects (src/gfx/pclit.c): the lights per pixel (or the vertex's colour in the parity profile), the
   texture through the hardware's filtering, the alpha test as discard. Writes colour and alpha in 0-1, alpha 1 being
   the game's 0x80, colour 1 a texel at full under a 0x80 vertex colour. pcshadow.glsl, pcvolume.glsl and pctone.glsl
   come before this from the loader: with the tone on, the light is linear and goes out through the tone curve. */
in vec3 v_pos;
in vec3 v_world;
in vec3 v_nrm;
in vec2 v_uv;
in vec3 v_lit;
in vec3 v_emit;
in float v_alpha;
in vec3 v_vertex;
out vec4 o_col;

uniform mat4 u_lv;
uniform mat4 u_world;     /* object to world: the volume is in the world */
uniform vec4 u_ambient;
uniform vec4 u_indirect;  /* the global ambient's part of u_ambient and its share: the volume takes its place */
uniform vec4 u_dir[3];
uniform vec4 u_col[3];
uniform vec4 u_shading;  /* x: 1 per pixel, 0 per vertex; y wrap, z rim, w specular */
uniform int u_points;
uniform vec4 u_point[16]; /* position and 1/radius, colour and falloff (0 smooth, 1 linear) */
uniform vec4 u_cone[8];   /* a spot's scaled aim and cos outer (gfx/pclit.h); 0 0 0 -1 a point light */
uniform int u_point_shadow[8]; /* the spot's shadow map, -1 none */
uniform sampler2D u_tex;
uniform ivec4 u_texmode;  /* x textured, y its alpha counts, z an RGBA image (alpha 255 = 1) */
uniform ivec4 u_atest;    /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                             7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels */

/* The eye in the object's space, from the local x view matrix. */
vec3 eye()
{
    vec4 r0 = vec4(u_lv[0][0], u_lv[1][0], u_lv[2][0], u_lv[3][0]);
    vec4 r1 = vec4(u_lv[0][1], u_lv[1][1], u_lv[2][1], u_lv[3][1]);
    vec4 r3 = vec4(u_lv[0][3], u_lv[1][3], u_lv[2][3], u_lv[3][3]);
    vec3 c0 = cross(r1.xyz, r3.xyz), c1 = cross(r3.xyz, r0.xyz), c2 = cross(r0.xyz, r1.xyz);
    return -(r0.w * c0 + r1.w * c1 + r3.w * c2) / dot(r0.xyz, c0);
}

float falloff(float x, float linear)
{
    x = clamp(x, 0.0, 1.0);
    return linear > 0.5 ? 1.0 - x : (1.0 - x * x) * (1.0 - x * x);
}

vec3 lit_per_pixel()
{
    vec3 n = normalize(v_nrm);
    vec3 v = normalize(eye() - v_pos);
    float wrap = u_shading.y;
    vec3 ambient = pc_light_in(u_ambient.rgb), e;
    if (u_indirect.w > 0.0 && pc_volume(v_world, normalize(mat3(u_world) * n), e)) {
        ambient = pc_light_in(max(u_ambient.rgb - u_indirect.rgb, vec3(0.0))) + u_indirect.w * pc_linear_in(e);
    }
    vec3 diffuse = ambient, shine = vec3(0.0);
    float sun = shadow_visibility(v_world); /* the sun is slot 0; the zones are rooms' light, not shadowed */
    for (int i = 0; i < 3; i++) {
        vec3 l = normalize(u_dir[i].xyz + vec3(0.0, 0.0, 1e-9));
        float nl = dot(n, l);
        float lit = i == 0 ? sun : 1.0;
        vec3 c = pc_light_in(u_col[i].rgb);
        diffuse += c * max((nl + wrap) / (1.0 + wrap), 0.0) * lit;
        if (i == 0) {
            shine += c * pow(max(dot(n, normalize(l + v)), 0.0), 24.0) * step(0.0, nl) * lit;
        }
    }
    for (int i = 0; i < u_points; i++) {
        vec3 l = u_point[2 * i].xyz - v_pos;
        float d = length(l);
        float f = falloff(d * u_point[2 * i].w, u_point[2 * i + 1].w);
        if (f <= 0.0) {
            continue;
        }
        l /= max(d, 1e-4);
        float cone = clamp(dot(-l, u_cone[i].xyz) - u_cone[i].w, 0.0, 1.0);
        f *= cone * cone * (3.0 - 2.0 * cone);
        if (f <= 0.0) {
            continue;
        }
        if (u_point_shadow[i] >= 0) {
            f *= spot_visibility(v_world, u_point_shadow[i]);
        }
        vec3 c = pc_light_in(u_point[2 * i + 1].rgb) * f;
        float nl = dot(n, l);
        diffuse += c * max((nl + wrap) / (1.0 + wrap), 0.0);
        shine += c * pow(max(dot(n, normalize(l + v)), 0.0), 24.0) * step(0.0, nl);
    }
    diffuse += ambient * u_shading.z * pow(1.0 - max(dot(n, v), 0.0), 3.0);
    return pc_light_in(v_emit) + pc_albedo_in(v_lit) * diffuse + u_shading.w * shine;
}

bool passes(float a)
{
    float ref = float(u_atest.y);
    switch (u_atest.x) {
    case 0: return false;
    case 1: return true;
    case 2: return a < ref;
    case 3: return a <= ref;
    case 4: return abs(a - ref) < 0.5;
    case 5: return a >= ref;
    case 6: return a > ref;
    default: return abs(a - ref) >= 0.5;
    }
}

/* A texture's or the untextured factor: in the light's space per pixel; the parity profile stays in the game's units. */
vec3 albedo(vec3 c)
{
    return u_shading.x == 0.0 ? c : pc_albedo_in(c);
}

void main()
{
    vec4 c = vec4(u_shading.x == 0.0 ? v_vertex : lit_per_pixel(), v_alpha);
    if (u_texmode.x != 0) {
        vec4 t = texture(u_tex, v_uv);
        c.rgb *= albedo(t.rgb);
        if (u_texmode.y != 0) {
            c.a *= u_texmode.z != 0 ? t.a : t.a * (255.0 / 128.0);
        }
    } else {
        /* Untextured, the game's colour shows as written: 0x80 is mid grey. Only a texture reads 0x80 as 1. */
        c.rgb *= albedo(vec3(128.0 / 255.0));
    }
    if (passes(c.a * 128.0) == (u_atest.z != 0)) {
        discard;
    }
    o_col = vec4(u_shading.x == 0.0 ? min(c.rgb, vec3(1.0)) : pc_tone_out(c.rgb), c.a);
}
