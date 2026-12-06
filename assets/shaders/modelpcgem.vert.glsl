/* A gem (the video option, gem.frag.glsl) that is a PC model's part: the .HGP's own streams as modelpc.vert.glsl
   reads them, and what the gem's shading asks of a vertex: its place and normal in the world, its normal as the
   file has it (the facets). SKINNED comes from the loader. */
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal; /* octahedral: x and y */
#if SKINNED
layout(location = 7) in uvec4 a_joints;
layout(location = 8) in vec4 a_weights;
layout(location = 9) in uvec4 a_normal_joint; /* x */
layout(location = 10) in uvec4 a_joints2;
layout(location = 11) in vec4 a_weights2;
layout(location = 12) in uvec2 a_run;
uniform samplerBuffer u_pool;
uniform samplerBuffer u_weights;
uniform samplerBuffer u_deltas;
uniform int u_joints;
uniform ivec2 u_blend;
vec3 row(uint joint, int r) { return texelFetch(u_pool, u_joints + int(joint) * 4 + r).xyz; }
#endif

uniform ivec4 u_format; /* x an octahedral normal, y a normal joint, z four more influences */
uniform mat4 u_lv;
uniform mat4 u_world;
out vec3 v_wpos;
out vec3 v_wnrm;
out vec3 v_lnrm;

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
    v_lnrm = n;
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
#else
    vec3 p = a_position;
#endif
    gl_Position = u_lv * vec4(p, 1.0);
    v_wpos = (u_world * vec4(p, 1.0)).xyz;
    v_wnrm = mat3(u_world) * n;
}
