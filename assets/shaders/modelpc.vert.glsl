/* A PC model's part (src/gfx/modelpc.c, docs/formats/hgp.md 4.10): the .HGP's own vertex streams, in the file's
   formats. Attribute locations are the format's uses; what a format does not have is said in u_format. It gives
   pclit.frag.glsl what pclit.vert.glsl gives it of the old meshes, and lights per vertex the same way: a converted
   model draws as its .GHG did. Colours in the game's units: 1 = the vertex colour as the game wrote it (0x80).
   SKINNED comes from the loader. */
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
uniform mat4 u_world; /* object to world, for the sun's shadow maps */
/* 0 skin: lit diffuse; 1 tric: vertex colour plus lit diffuse; 2 tricdv: lit vertex colour; 3 unlit: the vertex
   colour; 4 environment: the material's colour, the texture where the normal points; 5 the vertex colour, its
   alpha the light's own, which the game's lights do not have: none; 6 the material's colour times the vertex's (a
   file's `unlit`) */
uniform int u_kind;
uniform vec3 u_uvm[2]; /* the UVs' animation: two rows of an affine matrix (the identity: none) */
uniform vec4 u_env[4]; /* the environment's UV matrix in the object's space: rows 0 and 1, the offset in row 3 */
uniform vec4 u_diffuse; /* x128 */
uniform vec4 u_uvoff;   /* the material's UV offset, then the part's row offset (x4096) */
uniform vec4 u_ambient;
uniform vec4 u_dir[3];
uniform vec4 u_col[3];
uniform vec4 u_shading; /* x: 1 per pixel, 0 per vertex */

out vec3 v_pos;
out vec3 v_world;
out vec3 v_nrm;
out vec2 v_uv;
out vec3 v_lit;    /* what the lights multiply */
out vec3 v_emit;   /* what they add to */
out float v_alpha;
out vec3 v_vertex; /* the lit colour, when lit per vertex */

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

void main()
{
    vec3 n = normal();
#if SKINNED
    vec3 q = a_position;
    for (uint k = 0u; k < a_run.y && u_blend.y > 0; k++) {
        vec4 d = texelFetch(u_deltas, int(a_run.x + k));
        if (int(d.w) < u_blend.y) {
            q += texelFetch(u_weights, u_blend.x + int(d.w)).x * d.xyz;
        }
    }
    /* p' = the sum of w x (p x S[joint]); the normal by its own joint's 3 x 3, or by the same blend without one. The
       normal is not made unit here: the per-vertex light takes it as it comes, as the old path, and the per-pixel
       light makes it unit itself. */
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
    vec2 uv = a_uv + u_uvoff.xy;
    vec4 vertex = vec4(1.0);
#else
    vec3 p = a_position;
    vec2 uv = a_uv + u_uvoff.zw / 4096.0;
    if (u_kind == 2 || u_kind == 5) {
        uv += u_uvoff.xy;
    }
    vec4 vertex = u_format.w != 0 ? a_colour : vec4(1.0);
#endif
    gl_Position = u_lv * vec4(p, 1.0);
    v_world = (u_world * vec4(p, 1.0)).xyz;
    vec3 diffuse = u_diffuse.rgb / 128.0;
    v_lit = u_kind == 2 ? vertex.rgb : diffuse;
    v_emit = u_kind == 1 ? vertex.rgb : vec3(0.0);
    v_alpha = u_kind == 0 ? u_diffuse.a / 128.0 : vertex.a;
    v_pos = p;
    v_nrm = n;
    v_uv = uv;
    v_vertex = vec3(0.0);
    if (u_kind >= 3) {
        /* Not lit: the colour as it is. The normal after skinning, not made unit, as the game's program took it. */
        vec4 colour = u_kind == 3   ? vertex
                      : u_kind == 5 ? vec4(vertex.rgb, 0.0)
                      : u_kind == 6 ? vertex * u_diffuse / 128.0
                                    : u_diffuse / 128.0;
        v_uv = u_kind != 4 ? uv : vec2(dot(u_env[0].xyz, n), dot(u_env[1].xyz, n)) + u_env[3].xy;
        v_alpha = colour.a;
        v_vertex = min(colour.rgb, 255.0 / 128.0);
    } else if (u_shading.x == 0.0) {
        /* Per vertex, as the game's meshes were lit: the normal as it comes, the colour up to twice the vertex's. */
        vec3 l = u_ambient.rgb;
        for (int i = 0; i < 3; i++) {
            l += u_col[i].rgb * max(dot(u_dir[i].xyz, n), 0.0);
        }
        v_vertex = min(v_emit + v_lit * l, 255.0 / 128.0);
    }
    v_uv = vec2(dot(u_uvm[0], vec3(v_uv, 1.0)), dot(u_uvm[1], vec3(v_uv, 1.0)));
}
