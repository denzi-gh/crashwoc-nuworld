/* The sun's and the spots' shadow maps (src/gfx/pcshadow.c): the depth of a PC model's part from the light, out of
   the .HGP's own streams as modelpc.vert.glsl reads them: the positions, the influences, the shape deltas; the UVs
   for a cut-out material. world = object x u_world, then the map's matrix. SKINNED comes from the loader. */
layout(location = 0) in vec3 a_position;
layout(location = 3) in vec2 a_uv;
#if SKINNED
layout(location = 7) in uvec4 a_joints;
layout(location = 8) in vec4 a_weights;
layout(location = 10) in uvec4 a_joints2;
layout(location = 11) in vec4 a_weights2;
layout(location = 12) in uvec2 a_run;
uniform samplerBuffer u_pool;
uniform samplerBuffer u_weights;
uniform samplerBuffer u_deltas;
uniform int u_joints;
uniform ivec2 u_blend;
uniform ivec4 u_format; /* z: four more influences */
vec3 row(uint joint, int r) { return texelFetch(u_pool, u_joints + int(joint) * 4 + r).xyz; }
#endif

uniform mat4 u_world;
uniform mat4 u_vp;
uniform vec4 u_uvoff; /* the material's UV offset, then the part's row offset (x4096) */
out vec2 v_uv;

void main()
{
#if SKINNED
    vec3 q = a_position;
    for (uint k = 0u; k < a_run.y && u_blend.y > 0; k++) {
        vec4 d = texelFetch(u_deltas, int(a_run.x + k));
        if (int(d.w) < u_blend.y) {
            q += texelFetch(u_weights, u_blend.x + int(d.w)).x * d.xyz;
        }
    }
    vec3 p = vec3(0.0);
    int pairs = u_format.z != 0 ? 8 : 4;
    for (int k = 0; k < pairs; k++) {
        uint j = k < 4 ? a_joints[k] : a_joints2[k - 4];
        float w = k < 4 ? a_weights[k] : a_weights2[k - 4];
        if (w > 0.0) {
            p += w * (q.x * row(j, 0) + q.y * row(j, 1) + q.z * row(j, 2) + row(j, 3));
        }
    }
    v_uv = a_uv + u_uvoff.xy;
#else
    vec3 p = a_position;
    v_uv = a_uv + u_uvoff.zw / 4096.0 + u_uvoff.xy;
#endif
    gl_Position = u_vp * (u_world * vec4(p, 1.0));
}
