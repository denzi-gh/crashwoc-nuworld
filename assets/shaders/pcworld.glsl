/* The level's lights in the world (src/gfx/pcworld.c), for geometry lit per pixel as a whole: the new scenes' `lit`
   shading (docs/lgt-spec.md, paragraph 7, phase 5). Needs pcshadow.glsl, pcvolume.glsl and pctone.glsl before it. A
   fragment takes the ambient (the scene's irradiance volume where it lights) and the sun with its shadow, then the
   lights its grid cell lists. The same model as the objects' (pclit.frag.glsl):
   wrap, rim, a light specular, zones replacing the sun, local ambients replacing the ambient, shades darkening. */
uniform samplerBuffer u_world_lights; /* 4 texels a light: pos and 1/radius, colour and falloff, cone, kind */
uniform usamplerBuffer u_world_cells; /* per cell: the count, then 15 indices */
uniform vec4 u_world_grid;            /* the grid's x and z origin, 1 / cell side, 1 when there are lights */
uniform vec4 u_world_ambient;
uniform vec4 u_world_sun_dir;         /* towards the sun */
uniform vec4 u_world_sun_col;
uniform vec4 u_world_shading;         /* x unused, y wrap, z rim, w specular */

float pc_world_falloff(float x, float linear)
{
    x = clamp(x, 0.0, 1.0);
    return linear > 0.5 ? 1.0 - x : (1.0 - x * x) * (1.0 - x * x);
}

/* The light a surface at world position p with normal n, seen along v (towards the eye), receives: diffuse plus the
   level's specular, in the space pctone.glsl lights in (the game's units with the tone off): multiply by the albedo
   (through pc_albedo_in) and send the sum through pc_tone_out. occlusion (0-1, a material's ambient occlusion)
   dims the ambient only: the volume's, a local ambient's, and the rim it lights. */
vec3 pc_world_light_occluded(vec3 p, vec3 n, vec3 v, float occlusion)
{
    float wrap = u_world_shading.y;
    vec3 ambient = pc_light_in(u_world_ambient.rgb), e, diffuse = vec3(0.0), shine = vec3(0.0);
    if (pc_volume(p, n, e)) {
        ambient = pc_linear_in(e);
    }
    float sun_share = 1.0, shade = 1.0, ambient_weight = 0.0;
    vec3 local_ambient = vec3(0.0);
    if (u_world_grid.w > 0.0) {
        ivec2 c = ivec2(floor((p.xz - u_world_grid.xy) * u_world_grid.z));
        if (all(greaterThanEqual(c, ivec2(0))) && all(lessThan(c, ivec2(64)))) {
            int base = (c.y * 64 + c.x) * 16;
            int count = int(texelFetch(u_world_cells, base).r);
            for (int k = 0; k < count; k++) {
                int i = int(texelFetch(u_world_cells, base + 1 + k).r) * 4;
                vec4 lp = texelFetch(u_world_lights, i), lc = texelFetch(u_world_lights, i + 1);
                vec4 cone = texelFetch(u_world_lights, i + 2), kind = texelFetch(u_world_lights, i + 3);
                vec3 lcol = pc_light_in(lc.rgb);
                vec3 l = lp.xyz - p;
                float d = length(l);
                float f = pc_world_falloff(d * lp.w, lc.w);
                if (f <= 0.0) {
                    continue;
                }
                if (kind.x > 2.5) { /* a shade: the darkest wins */
                    shade = min(shade, 1.0 - f * lc.r); /* lc.r: how much of it, its live factor */
                    continue;
                }
                if (kind.x > 1.5) { /* a local ambient: the strongest replaces the level's */
                    if (f > ambient_weight) {
                        ambient_weight = f;
                        local_ambient = lcol;
                    }
                    continue;
                }
                if (kind.x > 0.5) { /* a zone: its direction replaces the sun's in proportion */
                    float nl = dot(n, cone.xyz);
                    diffuse += lcol * f * max((nl + wrap) / (1.0 + wrap), 0.0);
                    sun_share = min(sun_share, 1.0 - f);
                    continue;
                }
                l /= max(d, 1e-4);
                float k2 = clamp(dot(-l, cone.xyz) - cone.w, 0.0, 1.0);
                f *= k2 * k2 * (3.0 - 2.0 * k2);
                if (f <= 0.0) {
                    continue;
                }
                if (kind.y >= 0.0) {
                    f *= spot_visibility(p, int(kind.y));
                }
                float nl = dot(n, l);
                diffuse += lcol * f * max((nl + wrap) / (1.0 + wrap), 0.0);
                shine += lcol * f * pow(max(dot(n, normalize(l + v)), 0.0), 24.0) * step(0.0, nl);
            }
        }
    }
    ambient = mix(ambient, local_ambient, ambient_weight) * occlusion;
    vec3 s = normalize(u_world_sun_dir.xyz + vec3(0.0, 0.0, 1e-9));
    float sl = dot(n, s), lit = shadow_visibility(p) * sun_share;
    vec3 sun = pc_light_in(u_world_sun_col.rgb);
    diffuse += sun * lit * max((sl + wrap) / (1.0 + wrap), 0.0);
    shine += sun * lit * pow(max(dot(n, normalize(s + v)), 0.0), 24.0) * step(0.0, sl);
    diffuse += ambient + ambient * u_world_shading.z * pow(1.0 - max(dot(n, v), 0.0), 3.0);
    return (diffuse + u_world_shading.w * shine) * shade;
}

vec3 pc_world_light(vec3 p, vec3 n, vec3 v)
{
    return pc_world_light_occluded(p, n, v, 1.0);
}
