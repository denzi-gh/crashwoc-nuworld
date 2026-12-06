/* The sun's shadow maps (src/gfx/pcshadow.c): a caster's depth from the light. The vertices as the PC path decodes
   them (pclit.vert.glsl); world = object x u_world, then the cascade's matrix. SKINNED comes from the loader. */
#if SKINNED
layout(location = 0) in vec3 a_pos;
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
layout(location = 0) in vec4 a_pos;
layout(location = 1) in vec4 a_tex;
#endif

uniform mat4 u_world;
uniform mat4 u_vp;
uniform vec4 u_uvoff;
out vec2 v_uv;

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
    v_uv = a_uv + u_uvoff.xy;
#else
    vec3 p = a_pos.xyz;
    v_uv = (a_tex.xy + u_uvoff.zw) / 4096.0 + u_uvoff.xy;
#endif
    gl_Position = u_vp * (u_world * vec4(p, 1.0));
}
