/* The sun's shadow maps (src/gfx/pcshadow.c), shared by the PC path's fragment shaders: two cascades around the
   camera, each in two layers, the moving objects alone and everything. */
uniform sampler2DArrayShadow u_shadow_map;
uniform mat4 u_shadow_vp[2];
uniform vec4 u_shadow_sphere[2]; /* each cascade's centre and radius */
uniform vec4 u_shadow_info;      /* x on, y 1 / map side, z depth bias, w layer: 0 moving objects, 1 everything */

/* 1 in the light, 0 in shadow; fades out towards the far cascade's edge. */
float shadow_visibility(vec3 world)
{
    if (u_shadow_info.x == 0.0) {
        return 1.0;
    }
    float d0 = distance(world, u_shadow_sphere[0].xyz), d1 = distance(world, u_shadow_sphere[1].xyz);
    int c = d0 < u_shadow_sphere[0].w ? 0 : 1;
    if (c == 1 && d1 >= u_shadow_sphere[1].w) {
        return 1.0;
    }
    vec4 l = u_shadow_vp[c] * vec4(world, 1.0);
    vec3 q = l.xyz / l.w * 0.5 + 0.5;
    if (any(lessThan(q, vec3(0.0))) || any(greaterThan(q, vec3(1.0)))) {
        return 1.0;
    }
    float layer = float(c * 2) + u_shadow_info.w;
    float z = q.z - u_shadow_info.z * float(c + 1);
    float v = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 o = (vec2(float(i & 1), float(i >> 1)) - 0.5) * 1.5 * u_shadow_info.y;
        v += texture(u_shadow_map, vec4(q.xy + o, layer, z));
    }
    v *= 0.25;
    if (c == 1) {
        v = mix(v, 1.0, smoothstep(0.85 * u_shadow_sphere[1].w, u_shadow_sphere[1].w, d1));
    }
    return v;
}

/* Phase 4: the shadowed spots' maps, one perspective layer each. */
uniform sampler2DArrayShadow u_spot_map;
uniform mat4 u_spot_vp[4];

/* 1 in the spot's light, 0 in its shadow; map is the spot's layer. */
float spot_visibility(vec3 world, int map)
{
    vec4 l = u_spot_vp[map] * vec4(world, 1.0);
    if (l.w <= 0.0) {
        return 1.0;
    }
    vec3 q = l.xyz / l.w * 0.5 + 0.5;
    if (any(lessThan(q, vec3(0.0))) || any(greaterThan(q, vec3(1.0)))) {
        return 1.0;
    }
    float v = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 o = (vec2(float(i & 1), float(i >> 1)) - 0.5) * 1.5 / 1024.0;
        v += texture(u_spot_map, vec4(q.xy + o, float(map), q.z - 0.0002));
    }
    return v * 0.25;
}
