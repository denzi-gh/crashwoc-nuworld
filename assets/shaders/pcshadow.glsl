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

/* Phase 4: the shadowed spots' maps, one perspective layer each; after them, in the same texture, the shadowed
   point lights' (point_visibility). u_spot_vp: four spots, world to the spot's clip space; then two point lights,
   which are not matrices: column 0 the light's position and reach, column 1 the two terms of its maps' depth. */
uniform sampler2DArrayShadow u_spot_map;
uniform mat4 u_spot_vp[6];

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

/* 1 in a point light's light, 0 in its shadow; map is its place among the point lights drawn this frame. The light
   looks six ways, along the axis the pixel is farthest along; each view is a tile of 512 texels, four to a layer
   after the spots' four (src/gfx/pcshadow_point.c has the same views and tiles). The depth is compared a little
   nearer the light, by a share of the distance: a texel covers more the farther it lands. */
float point_visibility(vec3 world, int map)
{
    vec4 light = u_spot_vp[4 + map][0];
    vec2 depth = u_spot_vp[4 + map][1].xy;
    vec3 d = world - light.xyz, a = abs(d);
    float z;
    vec2 st;
    int face;
    if (a.x >= a.y && a.x >= a.z) {
        z = a.x;
        face = d.x >= 0.0 ? 0 : 1;
        st = vec2(d.x >= 0.0 ? d.z : -d.z, d.y);
    } else if (a.y >= a.z) {
        z = a.y;
        face = d.y >= 0.0 ? 2 : 3;
        st = vec2(d.y >= 0.0 ? -d.z : d.z, d.x);
    } else {
        z = a.z;
        face = d.z >= 0.0 ? 4 : 5;
        st = vec2(d.z >= 0.0 ? -d.x : d.x, d.y);
    }
    if (z >= light.w) {
        return 1.0; /* past the maps' reach: the light gives nothing there */
    }
    int tile = map * 6 + face;
    vec2 corner = vec2(float(tile & 1), float((tile >> 1) & 1)) * 0.5;
    vec2 q = clamp(st / (z * 1.04) * 0.5 + 0.5, 2.0 / 512.0, 1.0 - 2.0 / 512.0) * 0.5 + corner;
    float layer = float(4 + (tile >> 2));
    float zb = max(z * 0.985 - 0.02, 1e-4);
    float ref = (depth.x + depth.y / zb) * 0.5 + 0.5;
    float v = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 o = (vec2(float(i & 1), float(i >> 1)) - 0.5) * 1.5 / 1024.0;
        v += texture(u_spot_map, vec4(q + o, layer, ref));
    }
    return v * 0.25;
}

/* A shadowed local light's visibility: map as nw_pcshadow_spot_map gives it, a spot's layer or, from 4 up, a point
   light's place. */
float local_visibility(vec3 world, int map)
{
    return map < 4 ? spot_visibility(world, map) : point_visibility(world, map - 4);
}
