/* NuWorld's lit objects (src/gfx/pclit.c): the lights per pixel (or the vertex's colour in the parity profile), the
   texture through the hardware's filtering, the alpha test as discard. Writes colour and alpha in 0-1, alpha 1 being
   the game's 0x80, colour 1 a texel at full under a 0x80 vertex colour. pcshadow.glsl, pcvolume.glsl, pctone.glsl and
   pcworld.glsl come before this from the loader: with the tone on, the light is linear and goes out through the tone
   curve. */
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
uniform int u_point_shadow[8]; /* the light's shadow map (local_visibility), -1 none */
uniform float u_fade;     /* the object's fade, for the level's lights in the world (the uniforms above have it) */
uniform sampler2D u_tex;
uniform sampler2D u_surface;    /* a target for texture: row 0 at the top */
uniform sampler2DArray u_layers; /* a texture of layers: an animated sequence's images */
uniform int u_layer;            /* the image shown */
uniform vec2 u_dissolve;        /* a fade by height: whole at x, gone at y, in the object's y (equal: none) */
uniform ivec4 u_surface_mode;   /* x bilinear, y clamped along s, z along t */
uniform vec4 u_glass[3];        /* glass: [0] a pixel to the GS's coordinates (0: not glass), [1] and [2] the
                                   material's rows: offset xy, -, -; scale xy, limit zw */
uniform ivec4 u_texmode;  /* x textured (2: the target, 3: the layers), y its alpha counts, z an RGBA image (alpha 255 = 1), w a silhouette: 1 black
                             all over, 2 black as far as the alpha goes */
uniform ivec4 u_atest;    /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                             7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels, w the
                             blend takes the alpha for colour */
/* A PC model's physical part (`lit` with PBRM, docs/formats/hgp.md 5): x 1 physical, y roughness, z metallic factor;
   its maps (x normal, y emissive, z ORM) and its emission; the environment is pcworld.glsl's (ENVM, PROB). */
uniform vec4 u_pbr;
uniform ivec4 u_maps;
uniform vec3 u_emissive;
uniform sampler2D u_normal_map;
uniform sampler2D u_emissive_map;
uniform sampler2D u_orm_map;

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

/* An object's axis in the world, of length 1: normals turn with them, as the lights above do in the object's space. */
vec3 axis(vec3 a)
{
    return a / max(length(a), 1e-20);
}

/* Lit by the level's lights in the world (pcworld.glsl's lists; base from pc_world_cell), every one that reaches
   the pixel: where their grid reaches, they take the place of the object's own choice of lights, the uniforms above.
   The sums are those uniforms' (src/port/lightpc_eval.c), made at the pixel: a zone's and a local ambient's
   falloff, the darkest shade and the object's fade weigh a light's colour as the level wrote it, before it goes to
   the space the shader lights in; a point's falloff and a spot's cone weigh it there. */
vec3 lit_by_world(vec3 n, int base)
{
    vec3 nw = normalize(mat3(axis(u_world[0].xyz), axis(u_world[1].xyz), axis(u_world[2].xyz)) * n);
    vec3 v = normalize((u_world * vec4(eye(), 1.0)).xyz - v_world);
    float wrap = u_world_shading.y;
    int count = int(texelFetch(u_world_cells, base).r);
    /* What weighs every light first: the shades, the strongest local ambient, the zone that takes most of the sun. */
    float dim = 1.0, local = 0.0, sun_share = 1.0, zone_best = 0.0;
    vec3 local_ambient = vec3(0.0);
    for (int k = 0; k < count; k++) {
        int i = int(texelFetch(u_world_cells, base + 1 + k).r) * 4;
        float kind = texelFetch(u_world_lights, i + 3).x;
        if (kind < 0.5) {
            continue;
        }
        vec4 lp = texelFetch(u_world_lights, i), lc = texelFetch(u_world_lights, i + 1);
        float f = pc_world_falloff(distance(lp.xyz, v_world) * lp.w, lc.w);
        if (kind > 2.5) {
            dim = min(dim, 1.0 - f * lc.r); /* lc.r: how much of the shade, its live factor */
        } else if (kind > 1.5) {
            if (f > local) {
                local = f;
                local_ambient = lc.rgb;
            }
        } else {
            /* As the chosen lights do: the zone that counts most here takes the sun's place; one that is dark
               (switched off, or at the low point of its animation) takes nothing. */
            float score = f * dot(lc.rgb, vec3(0.3, 0.59, 0.11));
            if (score > zone_best) {
                zone_best = score;
                sun_share = 1.0 - f;
            }
        }
    }
    dim *= u_fade;
    vec3 ambient = pc_light_in(mix(u_world_ambient.rgb, local_ambient, local) * dim), e;
    if (local < 1.0 && pc_volume(v_world, nw, e)) {
        ambient = pc_light_in(local_ambient * (local * dim)) + (1.0 - local) * dim * pc_linear_in(e);
    }
    vec3 diffuse = ambient, shine = vec3(0.0);
    vec3 s = normalize(u_world_sun_dir.xyz + vec3(0.0, 0.0, 1e-9));
    float sl = dot(nw, s);
    vec3 sun = pc_light_in(u_world_sun_col.rgb * (sun_share * dim)) * shadow_visibility(v_world);
    diffuse += sun * max((sl + wrap) / (1.0 + wrap), 0.0);
    shine += sun * pow(max(dot(nw, normalize(s + v)), 0.0), 24.0) * step(0.0, sl);
    for (int k = 0; k < count; k++) {
        int i = int(texelFetch(u_world_cells, base + 1 + k).r) * 4;
        vec4 kind = texelFetch(u_world_lights, i + 3);
        if (kind.x > 1.5) {
            continue;
        }
        vec4 lp = texelFetch(u_world_lights, i), lc = texelFetch(u_world_lights, i + 1);
        vec4 cone = texelFetch(u_world_lights, i + 2);
        vec3 l = lp.xyz - v_world;
        float d = length(l);
        float f = pc_world_falloff(d * lp.w, lc.w);
        if (f <= 0.0) {
            continue;
        }
        if (kind.x > 0.5) { /* a zone: a room's light from its direction, not shadowed, no highlight */
            diffuse += pc_light_in(lc.rgb * (f * dim)) * max((dot(nw, cone.xyz) + wrap) / (1.0 + wrap), 0.0);
            continue;
        }
        l /= max(d, 1e-4);
        float c = clamp(dot(-l, cone.xyz) - cone.w, 0.0, 1.0);
        f *= c * c * (3.0 - 2.0 * c);
        if (f <= 0.0) {
            continue;
        }
        if (kind.y >= 0.0) {
            f *= local_visibility(v_world, int(kind.y));
        }
        vec3 col = pc_light_in(lc.rgb * dim) * f;
        float nl = dot(nw, l);
        diffuse += col * max((nl + wrap) / (1.0 + wrap), 0.0);
        shine += col * pow(max(dot(nw, normalize(l + v)), 0.0), 24.0) * step(0.0, nl);
    }
    diffuse += ambient * u_world_shading.z * pow(1.0 - max(dot(nw, v), 0.0), 3.0);
    return pc_light_in(v_emit) + pc_albedo_in(v_lit) * diffuse + u_world_shading.w * shine;
}

vec3 lit_per_pixel()
{
    vec3 n = normalize(v_nrm);
    int cell;
    if (pc_world_cell(v_world, cell)) {
        return lit_by_world(n, cell);
    }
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
            f *= local_visibility(v_world, u_point_shadow[i]);
        }
        vec3 c = pc_light_in(u_point[2 * i + 1].rgb) * f;
        float nl = dot(n, l);
        diffuse += c * max((nl + wrap) / (1.0 + wrap), 0.0);
        shine += c * pow(max(dot(n, normalize(l + v)), 0.0), 24.0) * step(0.0, nl);
    }
    diffuse += ambient * u_shading.z * pow(1.0 - max(dot(n, v), 0.0), 3.0);
    return pc_light_in(v_emit) + pc_albedo_in(v_lit) * diffuse + u_shading.w * shine;
}

/* A normal map's frame at the pixel, in the world: from how the point and the UV change across it (the parts carry
   no tangents), the handedness of glTF's tangents (scenepc.frag.glsl's map_frame without the mesh's tangent). */
mat3 map_frame(vec3 n, vec2 uv)
{
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    vec3 a = cross(dp2, n), b = cross(n, dp1);
    vec3 t = a * duv1.x + b * duv2.x;
    vec3 down = a * duv1.y + b * duv2.y;
    float size = max(dot(t, t), dot(down, down));
    return size > 1e-20 ? mat3(t * inversesqrt(size), down * inversesqrt(size), n) : mat3(vec3(0.0), vec3(0.0), n);
}

/* A physical part's colour: tex is its texture's albedo (in the light's space). Metallic and roughness, the direct
   light GGX (pcworld.glsl's pc_material_brdf), the indirect the ambient or the irradiance volume, the reflection
   the environment's: as the scenes' `lit` with PBRM, lit by the level's lights in the world where their grid
   reaches, else by the object's own (its three and its points). */
vec3 shade_physical(vec3 tex, vec2 uv)
{
    vec3 base = pc_albedo_in(v_lit) * tex;
    mat3 basis = mat3(axis(u_world[0].xyz), axis(u_world[1].xyz), axis(u_world[2].xyz));
    vec3 n = normalize(basis * normalize(v_nrm));
    vec3 v = normalize((u_world * vec4(eye(), 1.0)).xyz - v_world);
    if (u_maps.x != 0) {
        vec3 bent = map_frame(n, uv) * (texture(u_normal_map, uv).xyz * 2.0 - 1.0);
        n = dot(bent, bent) > 1e-8 ? normalize(bent) : n;
    }
    vec3 orm = u_maps.z != 0 ? texture(u_orm_map, uv).rgb : vec3(1.0);
    float rough = clamp(orm.g * u_pbr.y, 0.0, 1.0), metal = clamp(orm.b * u_pbr.z, 0.0, 1.0);
    vec3 emit = pc_light_in(u_emissive * (u_maps.y != 0 ? texture(u_emissive_map, uv).rgb : vec3(1.0)));
    vec3 light;
    int cell;
    if (pc_world_cell(v_world, cell)) {
        light = pc_world_shade(v_world, n, v, orm.r, true, base, rough, metal) * u_fade;
    } else {
        /* the object's lights are in its own space: the normal and the eye taken back there */
        vec3 no = normalize(transpose(basis) * n), vo = normalize(eye() - v_pos);
        vec3 direct = vec3(0.0);
        float sun = shadow_visibility(v_world);
        for (int i = 0; i < 3; i++) {
            vec3 l = normalize(u_dir[i].xyz + vec3(0.0, 0.0, 1e-9));
            direct += pc_light_in(u_col[i].rgb) * pc_material_brdf(no, vo, l, base, rough, metal) * (i == 0 ? sun : 1.0);
        }
        for (int i = 0; i < u_points; i++) {
            vec3 l = u_point[2 * i].xyz - v_pos;
            float d = length(l);
            float f = falloff(d * u_point[2 * i].w, u_point[2 * i + 1].w);
            l /= max(d, 1e-4);
            float cone = clamp(dot(-l, u_cone[i].xyz) - u_cone[i].w, 0.0, 1.0);
            f *= cone * cone * (3.0 - 2.0 * cone);
            if (f > 0.0 && u_point_shadow[i] >= 0) {
                f *= local_visibility(v_world, u_point_shadow[i]);
            }
            if (f > 0.0) {
                direct += pc_light_in(u_point[2 * i + 1].rgb) * f * pc_material_brdf(no, vo, l, base, rough, metal);
            }
        }
        vec3 ambient = pc_light_in(u_ambient.rgb), e;
        if (u_indirect.w > 0.0 && pc_volume(v_world, n, e)) {
            ambient = pc_light_in(max(u_ambient.rgb - u_indirect.rgb, vec3(0.0))) + u_indirect.w * pc_linear_in(e);
        }
        vec3 weight;
        vec3 environment = pc_environment_specular(v_world, n, v, base, rough, metal, orm.r, weight);
        if (all(equal(weight, vec3(0.0)))) {
            /* no cube reaches the model: the ambient light stands for a flat sky, or a metal would be black */
            weight = pc_environment_weight(mix(vec3(0.04), nw_hdr ? base : pc_decode(base), metal), rough,
                                           max(dot(n, v), 0.0));
            environment = ambient * weight * orm.r;
        }
        light =direct + ambient * orm.r * base * (1.0 - metal) * (1.0 - weight) + environment;
    }
    return pc_light_in(v_emit) * tex + light + emit;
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

/* A target's texel: the frame's copy where the draw reads the scene behind it, which has its fog already. */
vec4 surface_texel(ivec2 p, ivec2 size)
{
    p.x = u_surface_mode.y != 0 ? clamp(p.x, 0, size.x - 1) : ((p.x % size.x) + size.x) % size.x;
    p.y = u_surface_mode.z != 0 ? clamp(p.y, 0, size.y - 1) : ((p.y % size.y) + size.y) % size.y;
    vec4 s = texelFetch(u_surface, ivec2(p.x, size.y - 1 - p.y), 0);
    s.rgb = nw_fog_behind(s.rgb);
    return nw_hdr_sample(s);
}

vec4 surface(vec2 uv)
{
    ivec2 size = textureSize(u_surface, 0);
    vec2 t = uv * vec2(size);
    if (u_surface_mode.x == 0) {
        return surface_texel(ivec2(floor(t)), size);
    }
    t -= 0.5;
    ivec2 i = ivec2(floor(t));
    vec2 f = t - floor(t);
    return mix(mix(surface_texel(i, size), surface_texel(i + ivec2(1, 0), size), f.x),
               mix(surface_texel(i + ivec2(0, 1), size), surface_texel(i + 1, size), f.x), f.y);
}

void main()
{
    bool physical = u_pbr.x > 0.5 && u_shading.x != 0.0;
    vec4 c = vec4(u_shading.x == 0.0 ? v_vertex : physical ? vec3(1.0) : lit_per_pixel(), v_alpha);
    vec2 uv = v_uv;
    if (u_glass[0].x != 0.0) {
        vec2 gs = gl_FragCoord.xy * u_glass[0].xy + u_glass[0].zw;
        uv = min(gs * u_glass[2].xy + u_glass[1].xy + v_uv, u_glass[2].zw);
    }
    if (u_texmode.x == 2) {
        vec4 t = surface(uv);
        c.rgb *= albedo(t.rgb);
        if (u_texmode.y != 0) {
            c.a *= t.a;
        }
    } else if (u_texmode.x != 0) {
        vec4 t = u_texmode.x == 3 ? texture(u_layers, vec3(uv, float(u_layer))) : texture(u_tex, uv);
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
    if (u_dissolve.x != u_dissolve.y) {
        /* fewer of an ordered pattern's pixels as the height goes: a fade that needs no blend, so the depth stays */
        const float pattern[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0,
                                            7.0, 13.0, 5.0);
        ivec2 q = ivec2(gl_FragCoord.xy) & 3;
        float keep = smoothstep(0.0, 1.0, (v_pos.y - u_dissolve.y) / (u_dissolve.x - u_dissolve.y));
        if (keep * 16.0 <= pattern[q.x + q.y * 4]) {
            discard;
        }
    }
    if (u_texmode.w != 0) {
        /* a short ramp at the edge of a shape its texture's alpha draws (feathers, hair), nothing past it; the alpha
           in the steps the old meshes' silhouettes have it (128 to 1), which the ramp would show apart */
        o_col = vec4(0.0, 0.0, 0.0, u_texmode.w == 2 ? smoothstep(0.08, 0.4, floor(c.a * 128.0 + 1e-3) / 128.0) : 1.0);
        return;
    }
    if (u_atest.w != 0) {
        o_col = vec4(vec3(c.a), c.a);
        return;
    }
    if (physical) {
        c.rgb = shade_physical(c.rgb, uv);
    }
    o_col = vec4(u_shading.x == 0.0 ? min(c.rgb, vec3(1.0)) : pc_tone_out(c.rgb), c.a);
}
