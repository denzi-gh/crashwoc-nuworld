/* A PC model's part under one of the port's effect materials (src/gfx/modelpcfx.c, docs/formats/hgp.md 7): the
   .HGP's own vertex streams, as modelpc.vert.glsl reads them, to modelpcfx.frag.glsl. An effect paints the part
   itself: what it takes of the vertex is its place, its normal and its colour as the game's lights leave it, per
   vertex. Colours in the game's units: 1 = 0x80. SKINNED comes from the loader. */
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal; /* octahedral: x and y */
layout(location = 3) in vec2 a_uv;
#if SKINNED
layout(location = 7) in uvec4 a_joints;
layout(location = 8) in vec4 a_weights;
layout(location = 9) in uvec4 a_normal_joint; /* x */
layout(location = 10) in uvec4 a_joints2;
layout(location = 11) in vec4 a_weights2;
layout(location = 12) in uvec2 a_run; /* the vertex's shape deltas: first row, rows */
uniform samplerBuffer u_pool;    /* the frame's skin matrices, four texels each */
uniform samplerBuffer u_weights; /* the frame's shape weights */
uniform samplerBuffer u_deltas;  /* the part's deltas: the position's, and the shape within the layer */
uniform int u_joints;            /* the model's first texel in the pool */
uniform ivec2 u_blend;           /* the layer's first weight, its shapes (0: none drawn) */
vec3 row(uint joint, int r) { return texelFetch(u_pool, u_joints + int(joint) * 4 + r).xyz; }
#else
layout(location = 5) in vec4 a_colour;
#endif

uniform ivec4 u_format; /* x an octahedral normal, y a normal joint, z four more influences, w a colour */
uniform mat4 u_lv;
/* 0 skin: lit diffuse; 1 tric: vertex colour plus lit diffuse; 2 tricdv: lit vertex colour; 3 unlit: the vertex
   colour; 5 the vertex colour, its alpha none (modelpc.vert.glsl's numbers) */
uniform int u_kind;
uniform vec4 u_diffuse; /* x128 */
uniform vec4 u_uvoff;   /* the material's UV offset, then the part's row offset (x4096) */
uniform vec4 u_ambient;
uniform vec4 u_dir[3];
uniform vec4 u_col[3];
/* The effect (gfx/rndr.h nw_rndr_mtl_fx): [0].x its kind. 1 the vortex: [1] the disc's centre and half size in the
   part's y z. 3 gloss: [2].w -2 with [3].w a time, the part bobs; [2].w -3 with [3] a ring, the part bends round
   it. 4 a glow shell: [0].y how far back, [3].w how far out. */
uniform vec4 u_fx[4];

out vec3 v_pos;
out vec3 v_nrm;
out vec2 v_uv;
out vec3 v_disc;   /* the vortex: where on its disc, and how deep */
out vec4 v_colour; /* the vertex's colour under the game's lights */

vec3 normal()
{
    if (u_format.x == 0) {
        return a_normal;
    }
    vec3 n = vec3(a_normal.xy, 1.0 - abs(a_normal.x) - abs(a_normal.y));
    float t = max(-n.z, 0.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

/* The camera in u_lv's space: where its x, y and w rows all vanish. */
vec3 eye()
{
    vec4 r0 = vec4(u_lv[0][0], u_lv[1][0], u_lv[2][0], u_lv[3][0]);
    vec4 r1 = vec4(u_lv[0][1], u_lv[1][1], u_lv[2][1], u_lv[3][1]);
    vec4 r3 = vec4(u_lv[0][3], u_lv[1][3], u_lv[2][3], u_lv[3][3]);
    vec3 c0 = cross(r1.xyz, r3.xyz), c1 = cross(r3.xyz, r0.xyz), c2 = cross(r0.xyz, r1.xyz);
    return -(r0.w * c0 + r1.w * c1 + r3.w * c2) / dot(r0.xyz, c0);
}

/* A glow's shell: the part pushed back along the eye's ray, and out on the screen where it turns away from the
   eye, so the shell shows round its outline. */
vec4 shell(vec3 p, vec3 n)
{
    n = normalize(n);
    vec3 v = normalize(eye() - p);
    vec4 c = u_lv * vec4(p - v * u_fx[0].y, 1.0);
    vec4 d = u_lv * vec4(n, 0.0);
    vec2 dir = d.xy - c.xy * d.w / c.w;
    float side = sqrt(sqrt(max(1.0 - dot(n, v) * dot(n, v), 0.0)));
    if (dot(dir, dir) > 1e-12) {
        c.xy += normalize(dir) * side * u_fx[3].w * c.w;
    }
    return c;
}

/* A slow bob and tilt, each part in its own time (where it is on the screen says when). */
vec3 bob(vec3 p)
{
    float t = u_fx[3].w - 1.0;
    float ph = dot(u_lv[3].xy / max(abs(u_lv[3].w), 1e-4), vec2(9.3, 4.1));
    float tilt = 0.045 * sin(t * 1.15 + ph * 1.7);
    float c = cos(tilt), s = sin(tilt);
    p.yz = vec2(c * p.y - s * p.z, s * p.y + c * p.z);
    p.y += 0.012 * sin(t * 1.6 + ph);
    p.x += 0.008 * sin(t * 1.3 + ph * 2.3);
    return p;
}

/* A flat plate bent round a ring: [3] x how far the ring's axis is, y its curvature, z the plate's depth, w a
   squeeze along it. */
vec3 ring(vec3 p, inout vec3 n)
{
    float D = u_fx[3].x, k = u_fx[3].y, d = p.z + u_fx[3].z, x = p.x * u_fx[3].w;
    if (k < 1e-5) {
        return vec3(x, p.y, d - D);
    }
    float rho = 1.0 / k - d, th = k * x, c = cos(th), s = sin(th);
    n = vec3(n.x * c - n.z * s, n.y, n.x * s + n.z * c);
    return vec3(rho * s, p.y, 1.0 / k - D - rho * c);
}

void main()
{
    vec3 n = normal();
    int fx = int(u_fx[0].x);
#if SKINNED
    vec3 q = a_position;
    for (uint k = 0u; k < a_run.y && u_blend.y > 0; k++) {
        vec4 d = texelFetch(u_deltas, int(a_run.x + k));
        if (int(d.w) < u_blend.y) {
            q += texelFetch(u_weights, u_blend.x + int(d.w)).x * d.xyz;
        }
    }
    vec3 p = vec3(0.0), blended = vec3(0.0);
    int pairs = u_format.z != 0 ? 8 : 4;
    for (int k = 0; k < pairs; k++) {
        uint j = k < 4 ? a_joints[k] : a_joints2[k - 4];
        float w = k < 4 ? a_weights[k] : a_weights2[k - 4];
        if (w > 0.0) {
            p += w * (q.x * row(j, 0) + q.y * row(j, 1) + q.z * row(j, 2) + row(j, 3));
            blended += w * (n.x * row(j, 0) + n.y * row(j, 1) + n.z * row(j, 2));
        }
    }
    if (u_format.y != 0) {
        uint j = a_normal_joint.x;
        n = n.x * row(j, 0) + n.y * row(j, 1) + n.z * row(j, 2);
    } else {
        n = blended;
    }
    vec3 rest = q; /* the vortex's disc is in the part's own space, before its joints */
    vec2 uv = a_uv;
    vec4 vertex = vec4(1.0);
#else
    vec3 p = a_position;
    vec3 rest = a_position;
    vec2 uv = a_uv + u_uvoff.zw / 4096.0;
    vec4 vertex = u_format.w != 0 ? a_colour : vec4(1.0);
    if (fx == 3 && u_fx[2].w == -2.0 && u_fx[3].w > 0.0) {
        p = bob(p);
    }
#endif
    gl_Position = fx == 4 ? shell(p, n) : u_lv * vec4(p, 1.0);
#if !SKINNED
    if (fx == 3 && u_fx[2].w == -3.0 && u_fx[3].z > 0.0) {
        gl_Position = u_lv * vec4(ring(p, n), 1.0); /* the effect still reads the plate flat, its normal turned */
    }
#endif
    v_pos = p;
    v_nrm = n;
    v_uv = uv;
    v_disc = fx == 1 ? vec3((rest.yz - u_fx[1].xy) / u_fx[1].zw, uv.y) : vec3(0.0);
    vec3 light = u_ambient.rgb;
    for (int i = 0; i < 3; i++) {
        light += u_col[i].rgb * max(dot(u_dir[i].xyz, n), 0.0);
    }
    vec3 diffuse = u_diffuse.rgb / 128.0;
    vec4 colour = u_kind == 0   ? vec4(diffuse * light, u_diffuse.a / 128.0)
                  : u_kind == 1 ? vec4(vertex.rgb + diffuse * light, vertex.a)
                  : u_kind == 2 ? vec4(vertex.rgb * light, vertex.a)
                  : u_kind == 5 ? vec4(vertex.rgb, 0.0)
                                : vertex;
    v_colour = vec4(min(colour.rgb, 255.0 / 128.0), colour.a);
}
