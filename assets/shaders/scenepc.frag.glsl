/* The PC scene's meshes (src/gfx/scenepc.c): the texture through the hardware's filtering (or at the level the
   material's distance rule gives), the alpha test as discard. Writes colour and alpha in 0-1, alpha 1 being the game's
   0x80, colour 1 a texel at full under a 0x80 vertex colour, as the PC-light path does (pclit.frag.glsl). */
in vec2 v_uv;
in vec4 v_colour;
in float v_w;
in vec3 v_local;
in vec3 v_world;
in vec3 v_wnrm;
out vec4 o_col;

uniform sampler2D u_tex;
uniform ivec4 u_texmode;  /* x textured, y its alpha counts */
uniform vec4 u_texalpha;  /* x: alpha = the texel's (0-1) x this */
uniform vec4 u_lod;       /* x the distance rule is on: level = y + z x log2(w) */
uniform int u_screenmode; /* 1: the texture mapped to the screen (+ v_uv), 2: the frame copy so mapped */
uniform vec4 u_screen;    /* the screen as a part of the texture (xy), the most it reads (zw) */
uniform vec4 u_surface;   /* the viewport: x, y, width, height */
/* The enhanced water ([video] water): the frame's depth under it, read back as distances along the view. */
uniform sampler2D u_depth;
uniform ivec4 u_wfx;    /* x: 1 the pass reading the frame copy, 2 the surface's layer (0 retail); y: the glints add */
uniform vec4 u_depthab; /* a depth's clip z = x * w + y */
uniform vec4 u_eye;     /* the eye, in the object's space */
uniform vec4 u_sun;     /* toward the sun, in the object's space */
uniform vec4 u_suncol;  /* its colour, brightest channel 1 */
uniform int u_kind;       /* scenepc.vert.glsl's; 9 lit: pcworld.glsl's light per pixel, through pctone.glsl */
uniform mat4 u_lv;
uniform mat4 u_world;
uniform ivec4 u_atest;    /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                             7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels */

/* The look, in the game's units of distance (about a metre). */
const float SHORE = 0.35; /* water this deep along the view and shallower fades out at a shore */
const float DEEP = 3.0;   /* how deep the water takes most of its own colour */
const float FOAM = 0.3;   /* how far from a shore the foam reaches */
const float BUMP = 2.5;   /* how much the layer's light and dark tilt the surface for the sun */

/* The distance to what the frame shows at q (0-1 over the viewport); nothing drawn there, very far. */
float scene_w(vec2 q)
{
    float d = texture(u_depth, q).r;
    float den = d * 2.0 - 1.0 - u_depthab.x;
    return d >= 1.0 || abs(den) < 1e-7 ? 1e9 : u_depthab.y / den;
}

float luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

/* The eye in the world: in the object's space from the local x view matrix (pclit.frag.glsl), then placed. */
vec3 eye_world()
{
    vec4 r0 = vec4(u_lv[0][0], u_lv[1][0], u_lv[2][0], u_lv[3][0]);
    vec4 r1 = vec4(u_lv[0][1], u_lv[1][1], u_lv[2][1], u_lv[3][1]);
    vec4 r3 = vec4(u_lv[0][3], u_lv[1][3], u_lv[2][3], u_lv[3][3]);
    vec3 c0 = cross(r1.xyz, r3.xyz), c1 = cross(r3.xyz, r0.xyz), c2 = cross(r0.xyz, r1.xyz);
    vec3 e = -(r0.w * c0 + r1.w * c1 + r3.w * c2) / dot(r0.xyz, c0);
    return (u_world * vec4(e, 1.0)).xyz;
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

void main()
{
    vec4 c = v_colour;
    vec2 st = v_uv;
    vec2 q = vec2(0.0);
    float thick = 1e9;
    if (u_wfx.x != 0) {
        q = (gl_FragCoord.xy - u_surface.xy) / u_surface.zw;
        thick = max(scene_w(q) - v_w, 0.0);
    }
    if (u_screenmode != 0) {
        /* The pixel's place on the screen, from the top left, as a part of the texture, moved by the waves: the
           game's mapping takes the pixel's top left corner, which softens what it reads by half a pixel. */
        vec2 p = gl_FragCoord.xy - u_surface.xy;
        vec2 f = vec2(p.x - 0.5, u_surface.w - p.y - 0.5) / u_surface.zw;
        st = min(f * u_screen.xy + v_uv, u_screen.zw);
        if (u_screenmode == 2) {
            st = vec2(st.x / u_screen.x, 1.0 - st.y / u_screen.y);
        }
    }
    if (u_wfx.x == 1) {
        /* Refraction by depth: none where the water thins out at a shore, and none from what stands in front of the
           water (a post, Crash's legs), which retail bends in. */
        st = mix(q, st, clamp(thick / SHORE, 0.0, 1.0));
        if (scene_w(st) < v_w) {
            st = q;
        }
    }
    if (u_kind == 9) {
        /* Lit: albedo (vertex colour x diffuse x texel, 1 = 0x80 under a full texel) x the light, then the tone. */
        vec3 n = normalize(v_wnrm);
        vec3 v = normalize(eye_world() - v_world);
        /* Two-sided: the normal of the side the eye sees (by the triangle's own facing, not the winding). */
        vec3 f = cross(dFdx(v_world), dFdy(v_world));
        f = dot(f, v) < 0.0 ? -f : f;
        n = dot(n, f) < 0.0 ? -n : n;
        vec3 light = pc_world_light(v_world, n, v);
        vec4 t = vec4(128.0 / 255.0, 128.0 / 255.0, 128.0 / 255.0, 1.0);
        if (u_texmode.x != 0) {
            t = u_lod.x > 0.0 ? textureLod(u_tex, st, u_lod.y + u_lod.z * log2(max(v_w, 1e-6))) : texture(u_tex, st);
            if (u_texmode.y != 0) {
                c.a *= t.a * u_texalpha.x;
            }
        }
        if (passes(c.a * 128.0) == (u_atest.z != 0)) {
            discard;
        }
        o_col = vec4(pc_tone_out(pc_albedo_in(c.rgb) * pc_albedo_in(t.rgb) * light), c.a);
        return;
    }
    if (u_texmode.x != 0) {
        vec4 t = u_lod.x > 0.0 ? textureLod(u_tex, st, u_lod.y + u_lod.z * log2(max(v_w, 1e-6))) : texture(u_tex, st);
        c.rgb *= t.rgb;
        if (u_texmode.y != 0) {
            c.a *= t.a * u_texalpha.x;
        }
    } else {
        /* Untextured, the game's colour shows as written: 0x80 is mid grey. Only a texture reads 0x80 as 1. */
        c.rgb *= 128.0 / 255.0;
    }
    if (u_wfx.x == 1) {
        /* What is deep down, darker. */
        c.rgb *= mix(1.0, 0.72, 1.0 - exp(-thick / DEEP));
    } else if (u_wfx.x == 2 && u_texmode.x != 0) {
        /* The surface: thin over the shallows (the bottom shows), its own colour deep down, more of it at a
           glancing angle (Fresnel), soft at the shores with foam along them, the sun glinting on its relief. */
        float deep = 1.0 - exp(-thick / DEEP);
        vec2 e = 1.0 / vec2(textureSize(u_tex, 0));
        float h = luma(texture(u_tex, st).rgb);
        /* The surface's own facing (a waterfall stands upright), toward the eye, tilted by the texture's relief. */
        vec3 v = normalize(u_eye.xyz - v_local);
        vec3 face = normalize(cross(dFdx(v_local), dFdy(v_local)));
        face = dot(face, v) < 0.0 ? -face : face;
        vec3 tilt = vec3((h - luma(texture(u_tex, st + vec2(e.x, 0.0)).rgb)) * BUMP, 0.0,
                         (h - luma(texture(u_tex, st + vec2(0.0, e.y)).rgb)) * BUMP);
        vec3 n = normalize(face + tilt - face * dot(face, tilt));
        float fresnel = 0.02 + 0.98 * pow(1.0 - max(dot(n, v), 0.0), 5.0);
        float a = c.a * mix(0.45, 1.0, deep);
        a = min(a * (1.0 + 0.6 * fresnel), 1.0); /* the level's own surface, a little more of it edge-on */
        float band = 1.0 - smoothstep(0.0, FOAM, thick);
        float foam = band * smoothstep(0.45, 0.8, h + 0.3 * band);
        c.rgb = mix(c.rgb, vec3(1.0), foam * 0.8);
        float shore = smoothstep(0.0, SHORE, thick);
        a = max(a * shore, foam * smoothstep(0.0, 0.04, thick) * 0.85);
        if (u_wfx.y != 0) {
            vec3 hv = normalize(u_sun.xyz + v);
            vec3 glint = u_suncol.rgb * pow(max(dot(n, hv), 0.0), 120.0) * (0.3 + fresnel) * shore * 1.5;
            float a2 = clamp(a + max(glint.r, max(glint.g, glint.b)), 0.0, 1.0);
            c.rgb = a2 > 0.0 ? (c.rgb * a + glint) / a2 : c.rgb;
            a = a2;
        }
        c.a = a;
        if (u_wfx.z != 0) {
            c = vec4(clamp(thick / 4.0, 0.0, 1.0), fresnel, foam, 1.0); /* NUWORLD_WATER=debug */
        }
    }
    if (passes(c.a * 128.0) == (u_atest.z != 0)) {
        discard;
    }
    o_col = vec4(min(c.rgb, vec3(1.0)), c.a);
}
