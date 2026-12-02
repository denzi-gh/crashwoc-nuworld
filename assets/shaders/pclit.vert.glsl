/* NuWorld's lit objects (src/gfx/pclit.c). The meshes are the legacy path's (TRIC, TRICDV, SKIN): this decodes their
   vertices the same way, then lights in float, in the object's space. Colours in the game's units: 1 = the vertex
   colour as the game wrote it (0x80). SKINNED comes from the loader. */
#if SKINNED
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_nrm;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in uvec4 a_weight0;
layout(location = 4) in uvec4 a_weight1;
layout(location = 5) in uvec4 a_joint0;
layout(location = 6) in uvec4 a_joint1;
layout(location = 7) in uvec2 a_nrmjoint;
layout(location = 8) in uint a_delta;
uniform samplerBuffer u_pool;
uniform samplerBuffer u_weights;
uniform samplerBuffer u_deltas;
uniform int u_joints;
uniform ivec2 u_blend;
vec3 row(uint joint, int r) { return texelFetch(u_pool, u_joints + int(joint) * 4 + r).xyz; }
#else
layout(location = 0) in vec4 a_pos; /* xyz, the normal's x */
layout(location = 1) in vec4 a_tex; /* s, t, the normal's y and z, x4096 */
layout(location = 2) in vec4 a_col; /* 0x80 = 1 */
#endif

uniform mat4 u_lv;
uniform mat4 u_world; /* object to world, for the sun's shadow maps */
uniform int u_kind; /* 0 skin: lit diffuse; 1 tric: vertex colour plus lit diffuse; 2 tricdv: lit vertex colour */
uniform vec4 u_diffuse; /* x128 */
uniform vec4 u_uvoff;   /* the material's UV offset, then the geom's row offset (x4096) */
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

void main()
{
#if SKINNED
    vec3 q = a_pos;
    for (uint k = 0u; k < a_nrmjoint.y && u_blend.y > 0; k++) {
        vec4 d = texelFetch(u_deltas, int(a_delta + k));
        if (int(d.w) < u_blend.y) {
            q += texelFetch(u_weights, u_blend.x + int(d.w)).x * d.xyz;
        }
    }
    vec3 p = vec3(0.0);
    for (int k = 0; k < 8; k++) {
        uint j = k < 4 ? a_joint0[k] : a_joint1[k - 4];
        float w = float(k < 4 ? a_weight0[k] : a_weight1[k - 4]) / 32768.0;
        p += w * (q.x * row(j, 0) + q.y * row(j, 1) + q.z * row(j, 2) + row(j, 3));
    }
    vec3 n = a_nrm.x * row(a_nrmjoint.x, 0) + a_nrm.y * row(a_nrmjoint.x, 1) + a_nrm.z * row(a_nrmjoint.x, 2);
    vec2 uv = a_uv + u_uvoff.xy;
    vec4 vertex = vec4(1.0);
#else
    vec3 p = a_pos.xyz;
    vec3 n = vec3(a_pos.w, a_tex.zw / 4096.0);
    vec2 uv = (a_tex.xy + u_uvoff.zw) / 4096.0;
    if (u_kind == 2) {
        uv += u_uvoff.xy;
    }
    vec4 vertex = a_col / 128.0;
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
    if (u_shading.x == 0.0) {
        /* Per vertex, as the game's meshes were lit: the normal as it comes, the colour up to twice the vertex's. */
        vec3 l = u_ambient.rgb;
        for (int i = 0; i < 3; i++) {
            l += u_col[i].rgb * max(dot(u_dir[i].xyz, n), 0.0);
        }
        v_vertex = min(v_emit + v_lit * l, 255.0 / 128.0);
    }
}
