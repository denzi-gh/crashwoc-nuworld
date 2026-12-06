/* The level's lights in the world (src/gfx/pcworld.c), for what is lit per pixel by all of them: the new scenes' `lit`
   shading and the lit objects (docs/formats/lgt.md). Needs pcshadow.glsl, pcvolume.glsl and pctone.glsl before it. A
   fragment takes the ambient (the scene's irradiance volume where it lights) and the sun with its shadow, then the
   lights its grid cell lists. The same model as the objects' (pclit.frag.glsl):
   wrap, rim, a light specular, zones replacing the sun, local ambients replacing the ambient, shades darkening. */
uniform samplerBuffer u_world_lights; /* 4 texels a light: pos and 1/radius, colour and falloff, cone, kind */
uniform usamplerBuffer u_world_cells; /* per cell: the count, then 31 indices */
uniform vec4 u_world_grid;            /* the grid's x and z origin, 1 / cell side, 1 when there are lights */
uniform vec4 u_world_ambient;
uniform vec4 u_world_sun_dir;         /* towards the sun */
uniform vec4 u_world_sun_col;
uniform vec4 u_world_shading;         /* x unused, y wrap, z rim, w specular */
uniform samplerCube u_ibl_map;        /* ENVM, linear GGX-prefiltered radiance */
uniform vec4 u_ibl_params;            /* intensity, world-Y rotation, last roughness mip, reserved */
uniform samplerCube u_probe_map0, u_probe_map1;
uniform vec4 u_probe_min[2]; /* world minimum, edge blend distance */
uniform vec4 u_probe_max[2]; /* world maximum, intensity (zero disables) */
uniform vec4 u_probe_capture[2]; /* capture position, world-Y cube rotation */
uniform vec2 u_probe_lod; /* last mip per selected probe */

float pc_probe_weight(vec3 p, int i)
{
    if (u_probe_max[i].w <= 0.0) return 0.0;
    vec3 edge=min(p-u_probe_min[i].xyz,u_probe_max[i].xyz-p);
    float d=min(edge.x,min(edge.y,edge.z));
    return d < 0.0 ? 0.0 : u_probe_min[i].w > 0.0 ? smoothstep(0.0,u_probe_min[i].w,d) : 1.0;
}

vec3 pc_probe_direction(vec3 p, vec3 ray, int i)
{
    /* Exit intersection of a ray starting inside the axis-aligned projection box. Parallel axes
       cannot determine the exit. Subtract the capture position before rotating into cube space. */
    vec3 safe=vec3(abs(ray.x)>1e-7 ? ray.x : 1e-7,
                   abs(ray.y)>1e-7 ? ray.y : 1e-7,abs(ray.z)>1e-7 ? ray.z : 1e-7);
    vec3 far_t=max((u_probe_min[i].xyz-p)/safe,(u_probe_max[i].xyz-p)/safe);
    if(abs(ray.x)<=1e-7) far_t.x=1e20;
    if(abs(ray.y)<=1e-7) far_t.y=1e20;
    if(abs(ray.z)<=1e-7) far_t.z=1e20;
    vec3 corrected=p+ray*max(0.0,min(far_t.x,min(far_t.y,far_t.z)))-u_probe_capture[i].xyz;
    float cs=cos(u_probe_capture[i].w),sn=sin(u_probe_capture[i].w);
    corrected.xz=mat2(cs,-sn,sn,cs)*corrected.xz;
    return dot(corrected,corrected)>1e-14 ? corrected : ray;
}

/* Analytic split-sum environment BRDF (Karis/Lazarov). Avoids an extra LUT and sampler on GL 3.3.
   https://www.unrealengine.com/blog/physically-based-shading-on-mobile */
vec3 pc_environment_weight(vec3 f0, float roughness, float nv)
{
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * clamp(nv,0.0,1.0))) * r.x + r.y;
    vec2 ab = vec2(-1.04,1.04) * a + r.zw;
    return clamp(f0 * ab.x + ab.y, 0.0, 1.0);
}

vec3 pc_environment_specular(vec3 p, vec3 n, vec3 v, vec3 base, float roughness, float metallic,
                             float occlusion, out vec3 weight)
{
    weight = vec3(0.0);
    float w0=pc_probe_weight(p,0),w1=pc_probe_weight(p,1);
    float total=w0+w1,coverage=min(total,1.0);
    if (u_ibl_params.x <= 0.0 && total <= 0.0) return vec3(0.0);
    vec3 linear_base = nw_hdr ? base : pc_decode(base);
    weight = pc_environment_weight(mix(vec3(0.04),linear_base,metallic), roughness, max(dot(n,v),0.0));
    vec3 ray = reflect(-v,n);
    float cs = cos(u_ibl_params.y), sn = sin(u_ibl_params.y);
    vec3 global_ray=ray;
    global_ray.xz = mat2(cs,-sn,sn,cs) * global_ray.xz;
    vec3 radiance=vec3(0.0);
    if (u_ibl_params.x>0.0 && coverage<1.0)
        radiance=textureLod(u_ibl_map,global_ray,roughness*u_ibl_params.z).rgb*u_ibl_params.x*(1.0-coverage);
    if (w0>0.0) radiance+=textureLod(u_probe_map0,pc_probe_direction(p,ray,0),roughness*u_probe_lod.x).rgb*
                          u_probe_max[0].w*(w0/max(total,1.0));
    if (w1>0.0) radiance+=textureLod(u_probe_map1,pc_probe_direction(p,ray,1),roughness*u_probe_lod.y).rgb*
                          u_probe_max[1].w*(w1/max(total,1.0));
    /* Without a global environment, fade the indirect Fresnel energy with local coverage too. */
    vec3 brdf=weight;
    if (u_ibl_params.x<=0.0) weight*=coverage;
    return pc_linear_in(radiance * brdf * occlusion);
}

float pc_world_falloff(float x, float linear)
{
    x = clamp(x, 0.0, 1.0);
    return linear > 0.5 ? 1.0 - x : (1.0 - x * x) * (1.0 - x * x);
}

/* The light a surface at world position p with normal n, seen along v (towards the eye), receives: diffuse plus the
   level's specular, in the space pctone.glsl lights in (the game's units with the tone off): multiply by the albedo
   (through pc_albedo_in) and send the sum through pc_tone_out. occlusion (0-1, a material's ambient occlusion)
   dims the ambient only: the volume's, a local ambient's, and the rim it lights. */
/* Metallic/roughness direct light: GGX, Smith visibility and Schlick Fresnel. The pi scales the BRDF into the
   world's existing diffuse-light units (a white Lambert surface under a front light has value one). */
vec3 pc_material_brdf(vec3 n, vec3 v, vec3 l, vec3 base, float roughness, float metallic)
{
    float nl = max(dot(n, l), 0.0), nv = max(dot(n, v), 0.001);
    vec3 h = normalize(l + v + vec3(1e-10));
    float nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);
    float a = max(roughness * roughness, 0.002025), a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float distribution = a2 / max(3.14159265 * d * d, 1e-8);
    float visibility = 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) +
                                nv * sqrt(nl * nl * (1.0 - a2) + a2), 1e-5);
    vec3 f0 = mix(vec3(0.04), base, metallic);
    vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * base;
    return nl * (diffuse + 3.14159265 * distribution * visibility * fresnel);
}

/* Where p's lights are listed in u_world_cells (the count, then each light's index: four texels of u_world_lights
   from four times that); false where the grid does not reach, or with no lights this frame. The objects' shader
   (pclit.frag.glsl) reads the same lists with sums of its own. */
bool pc_world_cell(vec3 p, out int base)
{
    base = 0;
    if (u_world_grid.w > 0.0) {
        ivec2 c = ivec2(floor((p.xz - u_world_grid.xy) * u_world_grid.z));
        if (all(greaterThanEqual(c, ivec2(0))) && all(lessThan(c, ivec2(64)))) {
            base = (c.y * 64 + c.x) * 32;
            return true;
        }
    }
    return false;
}

vec3 pc_world_shade(vec3 p, vec3 n, vec3 v, float occlusion, bool physical,
                    vec3 base_colour, float roughness, float metallic)
{
    float wrap = u_world_shading.y;
    vec3 ambient = pc_light_in(u_world_ambient.rgb), e, diffuse = vec3(0.0), shine = vec3(0.0);
    if (pc_volume(p, n, e)) {
        ambient = pc_linear_in(e);
    }
    float sun_share = 1.0, shade = 1.0, ambient_weight = 0.0, zone_best = 0.0;
    vec3 local_ambient = vec3(0.0);
    vec3 direct = vec3(0.0);
    {
        int base;
        if (pc_world_cell(p, base)) {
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
                    if (physical) direct += lcol * f * pc_material_brdf(n, v, cone.xyz, base_colour, roughness, metallic);
                    else diffuse += lcol * f * max((nl + wrap) / (1.0 + wrap), 0.0);
                    /* The zone that counts most here takes the sun's place, as for objects; a dark one nothing. */
                    float score = f * dot(lc.rgb, vec3(0.3, 0.59, 0.11));
                    if (score > zone_best) {
                        zone_best = score;
                        sun_share = 1.0 - f;
                    }
                    continue;
                }
                l /= max(d, 1e-4);
                float k2 = clamp(dot(-l, cone.xyz) - cone.w, 0.0, 1.0);
                f *= k2 * k2 * (3.0 - 2.0 * k2);
                if (f <= 0.0) {
                    continue;
                }
                if (kind.y >= 0.0) {
                    f *= local_visibility(p, int(kind.y));
                }
                float nl = dot(n, l);
                if (physical) direct += lcol * f * pc_material_brdf(n, v, l, base_colour, roughness, metallic);
                else {
                    diffuse += lcol * f * max((nl + wrap) / (1.0 + wrap), 0.0);
                    shine += lcol * f * pow(max(dot(n, normalize(l + v)), 0.0), 24.0) * step(0.0, nl);
                }
            }
        }
    }
    ambient = mix(ambient, local_ambient, ambient_weight) * occlusion;
    vec3 s = normalize(u_world_sun_dir.xyz + vec3(0.0, 0.0, 1e-9));
    float sl = dot(n, s), lit = shadow_visibility(p) * sun_share;
    vec3 sun = pc_light_in(u_world_sun_col.rgb);
    if (physical) {
        direct += sun * lit * pc_material_brdf(n, v, s, base_colour, roughness, metallic);
        vec3 weight;
        vec3 environment = pc_environment_specular(p,n,v,base_colour,roughness,metallic,occlusion,weight);
        return (direct + ambient * base_colour * (1.0 - metallic) * (1.0-weight) + environment) * shade;
    }
    diffuse += sun * lit * max((sl + wrap) / (1.0 + wrap), 0.0);
    shine += sun * lit * pow(max(dot(n, normalize(s + v)), 0.0), 24.0) * step(0.0, sl);
    diffuse += ambient + ambient * u_world_shading.z * pow(1.0 - max(dot(n, v), 0.0), 3.0);
    return (diffuse + u_world_shading.w * shine) * shade;
}

vec3 pc_world_light(vec3 p, vec3 n, vec3 v)
{
    return pc_world_shade(p, n, v, 1.0, false, vec3(1.0), 1.0, 0.0);
}

vec3 pc_world_light_occluded(vec3 p, vec3 n, vec3 v, float occlusion)
{
    return pc_world_shade(p, n, v, occlusion, false, vec3(1.0), 1.0, 0.0);
}
