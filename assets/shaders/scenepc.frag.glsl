/* The PC scene's meshes (src/gfx/scenepc.c): the texture through the hardware's filtering (or at the level the
   material's distance rule gives), the alpha test as discard. Writes colour and alpha in 0-1, alpha 1 being the game's
   0x80, colour 1 a texel at full under a 0x80 vertex colour, as the PC-light path does (pclit.frag.glsl). */
in vec2 v_uv;
in vec4 v_colour;
in float v_w;
in vec3 v_local;
in vec3 v_world;
in vec3 v_wnrm;
in vec3 v_emit;
in vec4 v_wtan;
out vec4 o_col;

uniform sampler2D u_tex;
uniform ivec4 u_texmode;  /* x textured, y its alpha counts */
uniform vec4 u_texalpha;  /* x: alpha scale */
uniform vec4 u_lod;       /* x the distance rule is on: level = y + z x log2(w) */
uniform int u_screenmode; /* 1: texture screen mapping, 2: viewport copy, 3: the game's padded glass grab */
uniform vec4 u_screen;    /* the screen as a part of the texture (xy), the most it reads (zw) */
uniform vec4 u_surface;   /* the viewport: x, y, width, height */
/* The enhanced water ([video] water): the frame's depth under it, read back as distances along the view. */
uniform sampler2D u_depth;
uniform ivec4 u_wfx;    /* x: 1 the pass reading the frame copy, 2 the surface's layer (0 retail); y: the glints add */
uniform vec4 u_depthab; /* a depth's clip z = x * w + y */
uniform vec4 u_eye;     /* the eye, in the object's space */
uniform vec4 u_sun;     /* toward the sun, in the object's space */
uniform vec4 u_suncol;  /* its colour, brightest channel 1 */
uniform float u_wtime;  /* the frame's game time, seconds: the ripples move with it */
uniform vec2 u_flow;    /* the material's texture scroll, UV per second (0: still water) */
/* Water and lit materials do not sample simultaneously. Share the actual sampler uniforms too,
   keeping the complete shader within GL 3.3's minimum sixteen fragment samplers. */
#define u_flow_map u_normal_map /* RG signed flow, neutral 0.5 */
#define u_reflection_cube u_ibl_map
uniform ivec4 u_water_maps; /* x painted flow, y cubemap */
uniform vec4 u_water_params; /* flow strength, tiling, reflection strength, roughness */
uniform float u_cube_lod;
uniform int u_kind;       /* scenepc.vert.glsl's; 9 lit: pcworld.glsl's light per pixel, through pctone.glsl */
uniform mat4 u_lv;
uniform mat4 u_world;
/* lit: the material's maps (docs/gsp-spec.md MATL): x normal, y emissive, z ORM (its red the occlusion), w the mesh
   has tangents; the emissive colour (1 = white) the emissive texture scales */
uniform ivec4 u_maps;
uniform vec3 u_emissive;
uniform vec4 u_pbr; /* x physical, y roughness factor, z metallic factor */
uniform int u_linear_colour;
uniform int u_retail; /* converted scene's byte colour/alpha arithmetic, including depth cutoff */
uniform ivec4 u_alpha_sampler; /* exact alpha near a converted depth cutoff: enabled, linear, wrap U/V */
uniform sampler2D u_normal_map;
uniform sampler2D u_emissive_map;
uniform sampler2D u_orm_map;
uniform ivec4 u_atest;    /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                             7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels */

/* The look, in the game's units of distance (about a metre). */
const float SHORE = 0.35; /* water this deep along the view and shallower fades out at a shore */
const float DEEP = 3.0;   /* how deep the water takes most of its own colour */
const float FOAM = 0.3;   /* how far from a shore the foam reaches */
const float BUMP = 2.5;   /* how much the layer's light and dark tilt the surface for the sun */
const float RIPPLE = 1.0;    /* how much the procedural ripples tilt the surface */
const float RIPPLE_SIZE = 1.6; /* the longest ripple, in game units; three more octaves, each about half */
const float REFRACT = 0.012; /* how far the ripples move the refraction, as a part of the screen */
const vec2 WIND = vec2(0.30, 0.18); /* the still water's drift, game units per second */
const float SKIN = 0.15;  /* water no deeper than this anywhere within RING is a skin, not a shore */
const float RING = 2.0;   /* how far around a pixel the skin test looks, game units */

/* Gradient noise with its derivatives (value, d/dx, d/dy), quintic; an integer hash keeps it exact far out. */
vec2 gradient_at(vec2 cell)
{
    uvec2 q = uvec2(ivec2(cell)) * uvec2(1597334673u, 3812015801u);
    uint h = (q.x ^ q.y) * 1597334673u;
    float a = float(h >> 8) * (6.28318531 / 16777216.0);
    return vec2(cos(a), sin(a));
}

vec3 noised(vec2 p)
{
    vec2 i = floor(p), f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    vec2 ga = gradient_at(i), gb = gradient_at(i + vec2(1.0, 0.0));
    vec2 gc = gradient_at(i + vec2(0.0, 1.0)), gd = gradient_at(i + vec2(1.0, 1.0));
    float va = dot(ga, f), vb = dot(gb, f - vec2(1.0, 0.0));
    float vc = dot(gc, f - vec2(0.0, 1.0)), vd = dot(gd, f - vec2(1.0, 1.0));
    float k = va - vb - vc + vd;
    return vec3(va + u.x * (vb - va) + u.y * (vc - va) + u.x * u.y * k,
                ga + u.x * (gb - ga) + u.y * (gc - ga) + u.x * u.y * (ga - gb - gc + gd) +
                    du * (u.yx * k + vec2(vb, vc) - va));
}

/* Two axes along a surface with normal face: x and z for level water, x and y for a waterfall facing z. */
void surface_axes(vec3 face, out vec3 t, out vec3 b)
{
    t = abs(face.x) < 0.9 ? normalize(vec3(1.0, 0.0, 0.0) - face * face.x)
                          : normalize(vec3(0.0, 0.0, 1.0) - face * face.z);
    b = cross(face, t);
}

/* The slope of the ripples at q (on the surface, game units), drifting with the flow (units per second) and the
   wind; octaves smaller than about a pixel (footprint: units a pixel spans) fade out instead of shimmering. */
vec2 ripples(vec2 q, vec2 drift, float footprint)
{
    const mat2 TURN = mat2(0.8, 0.6, -0.6, 0.8);
    mat2 r = mat2(1.0);
    vec2 slope = vec2(0.0);
    float f = 1.0 / RIPPLE_SIZE, a = 1.0;
    for (int k = 0; k < 4; k++) {
        float fade = 1.0 - smoothstep(0.25, 0.7, footprint * f);
        vec2 move = drift + WIND * (1.0 + 0.5 * float(k));
        vec3 n = noised(r * (q - move * u_wtime) * f + vec2(float(k) * 17.3));
        slope += a * fade * f * (transpose(r) * n.yz);
        r = TURN * r;
        f *= 2.03;
        a *= 0.42;
    }
    return slope * RIPPLE_SIZE;
}

/* The texture's scroll (u_flow, UV per second) as a speed on the surface, through how UV and the surface's axes
   change across the pixel. */
vec2 flow_on_surface(vec2 uv, vec2 q)
{
    if (dot(u_flow, u_flow) == 0.0) {
        return vec2(0.0);
    }
    mat2 duv = mat2(dFdx(uv), dFdy(uv)), dq = mat2(dFdx(q), dFdy(q));
    float det = determinant(duv);
    return abs(det) < 1e-12 ? vec2(0.0) : dq * inverse(duv) * u_flow;
}

/* The distance to what the frame shows at q (0-1 over the viewport); nothing drawn there, very far. */
float scene_w(vec2 q)
{
    float d = texture(u_depth, q).r;
    float den = d * 2.0 - 1.0 - u_depthab.x;
    return d >= 1.0 || abs(den) < 1e-7 ? 1e9 : u_depthab.y / den;
}

/* SSR in the current draw's local space. Only accept a crossing from in front of the opaque depth image;
   an occluded origin is not a hit. Reflections must travel above the water plane. Fade valid hits at the screen
   edges and distance limit into the cubemap. No history buffer or screen-space feedback is used. */
vec4 water_ssr(vec3 origin, vec3 ray, vec3 face)
{
    if (dot(ray,face) <= 0.0) return vec4(0.0);
    vec4 start = u_lv * vec4(origin,1.0);
    if (start.w <= 0.0) return vec4(0.0);
    vec2 start_uv = start.xy / start.w * 0.5 + 0.5;
    if (any(lessThan(start_uv,vec2(0.0))) || any(greaterThan(start_uv,vec2(1.0)))) return vec4(0.0);
    float previous = start.w - scene_w(start_uv);
    if (previous >= 0.0) return vec4(0.0);
    float step_size = 0.18, distance = 0.12, previous_distance = 0.0;
    for (int i = 0; i < 32; i++) {
        vec3 point = origin + ray * distance;
        vec4 clip = u_lv * vec4(point, 1.0);
        if (clip.w <= 0.0) break;
        vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(uv,vec2(0.0))) || any(greaterThan(uv,vec2(1.0)))) break;
        float delta = clip.w - scene_w(uv);
        if (delta > 0.0 && previous <= 0.0 && delta < max(0.35, step_size * 2.0)) {
            /* Locate the crossing within its coarse interval. Without this refinement a small camera/ray
               change can switch march steps and jump across several source pixels. No temporal history. */
            float lo=previous_distance, hi=distance;
            for (int refine=0;refine<4;refine++) {
                float mid=(lo+hi)*0.5;
                vec4 projected=u_lv*vec4(origin+ray*mid,1.0);
                vec2 at=projected.xy/projected.w*0.5+0.5;
                if (projected.w-scene_w(at)>0.0) hi=mid; else lo=mid;
            }
            vec4 hit=u_lv*vec4(origin+ray*hi,1.0);
            uv=hit.xy/hit.w*0.5+0.5;
            vec2 edge = min(uv,1.0-uv);
            float confidence = smoothstep(0.0,0.08,min(edge.x,edge.y)) * (1.0-smoothstep(20.0,40.0,hi));
            vec2 r = vec2(u_water_params.w * 0.008);
            vec3 colour = texture(u_tex,uv).rgb;
            colour += texture(u_tex,clamp(uv+vec2(r.x,0),0.0,1.0)).rgb;
            colour += texture(u_tex,clamp(uv-vec2(r.x,0),0.0,1.0)).rgb;
            colour += texture(u_tex,clamp(uv+vec2(0,r.y),0.0,1.0)).rgb;
            colour += texture(u_tex,clamp(uv-vec2(0,r.y),0.0,1.0)).rgb;
            return vec4(colour*0.2,confidence);
        }
        previous = delta;
        previous_distance = distance;
        distance += step_size;
        step_size *= 1.16;
    }
    return vec4(0.0);
}

vec2 water_refraction(vec2 q, vec2 st, vec3 plane, float thin)
{
    /* Compare at the sampled position, not at q: on a receding water plane an above-water actor can be
       farther away than the water at q. Its displaced silhouette must still be rejected. Check all four
       colour-filter taps, since a nearest depth lookup can miss a foreground texel at an object's edge.
       plane is (1/w, d(1/w)/du, d(1/w)/dv); it is affine across the projected triangle. Near-contact
       detail must also bend less at the source: the depth at q can be a distant river bed while st samples
       a shoe just under the surface. Full displacement there detaches a second copy of the shoe. */
    ivec2 size = textureSize(u_depth, 0);
    vec2 uv = clamp(st, 0.5 / vec2(size), 1.0 - 0.5 / vec2(size));
    for (int pass = 0; pass < 2; pass++) {
        ivec2 base = ivec2(floor(uv * vec2(size) - 0.5));
        float gap = 1e9;
        for (int y = 0; y < 2; y++) {
            for (int x = 0; x < 2; x++) {
                ivec2 at = clamp(base + ivec2(x,y), ivec2(0), size-1);
                vec2 tap = (vec2(at) + 0.5) / vec2(size);
                float inv = plane.x + dot(plane.yz, tap-q);
                float d = texelFetch(u_depth, at, 0).r;
                float water_depth = (u_depthab.x + u_depthab.y * inv) * 0.5 + 0.5;
                if (inv <= 0.0 || d < water_depth - 1e-6) return q;
                if (pass == 0 && thin < 1.0 && d < 1.0) {
                    float den = d * 2.0 - 1.0 - u_depthab.x;
                    if (abs(den) >= 1e-7) gap = min(gap, max(u_depthab.y / den - 1.0 / inv, 0.0));
                }
            }
        }
        if (pass == 0) {
            float amount = max(clamp(gap / SHORE, 0.0, 1.0), thin);
            if (amount < 1.0) {
                uv = mix(q, uv, amount);
                continue; /* recheck the shortened lookup: it can cross a different foreground silhouette */
            }
        }
        return uv;
    }
    return uv;
}

vec2 water_drift(vec2 q)
{
    return u_wfx.w != 0 && u_water_maps.x != 0
        ? (texture(u_flow_map,q*u_water_params.y).rg*2.0-1.0)*u_water_params.x : vec2(0.0);
}

/* How much of the water here is a skin (1) rather than a shore (0): a layer laid on a bed at about its own height
   (COLD_B's lake) is thin everywhere, a shore only along its edge with deeper water within RING. Eight samples on a
   ring around the pixel, the water's distance there carried along its plane (1/w is linear on the screen); what
   lies in front of the plane (land, Crash) counts as nothing, the sky or a gap far behind it as unknown. */
float skin(vec2 q, float thick)
{
    float lx = length(dFdx(v_local)), ly = length(dFdy(v_local));
    float px = clamp(RING / max(sqrt(lx * ly), 1e-5), 3.0, 48.0);
    float inv = 1.0 / max(v_w, 1e-6);
    vec2 dinv = vec2(dFdx(inv), dFdy(inv));
    float most = thick;
    /* most only grows: once it reaches SKIN the final result is already zero. Evaluate every derivative above
       before leaving, including in fragments whose neighbours still need the ring test. */
    if (most >= SKIN) return 0.0;
    for (int i = 0; i < 8; i++) {
        float a = float(i) * 0.78539816;
        vec2 o = vec2(cos(a), sin(a)) * px;
        float wi = inv + dot(dinv, o);
        vec2 at = q + o / u_surface.zw;
        if (wi > 0.0 && all(greaterThanEqual(at, vec2(0.0))) && all(lessThanEqual(at, vec2(1.0)))) {
            float d = scene_w(at) - 1.0 / wi;
            most = d < 20.0 ? max(most, d) : most;
            if (most >= SKIN) return 0.0;
        }
    }
    return 1.0 - smoothstep(SKIN * 0.4, SKIN, most);
}

float luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

/* The eye in the world: in the object's space from the local x view matrix (pclit.frag.glsl), then placed. */
vec3 eye_world()
{
    vec4 r0 = vec4(u_lv[0][0], u_lv[1][0], u_lv[2][0], u_lv[3][0]);
    vec4 r1 = vec4(u_lv[0][1], u_lv[1][1], u_lv[2][1], u_lv[3][1]);
    vec4 r3 = vec4(u_lv[0][3], u_lv[1][3], u_lv[2][3], u_lv[3][3]);
    vec3 c0 = cross(r1.xyz, r3.xyz), c1 = cross(r3.xyz, r0.xyz), c2 = cross(r0.xyz, r1.xyz);
    vec3 e = -(r0.w * c0 + r1.w * c1 + r3.w * c2) / dot(r0.xyz, c0);
    return (u_world * vec4(e, 1.0)).xyz;
}

/* The surface's frame for a normal map at a lit pixel with normal n: the mesh's tangent where it has them, else one
   from how the point and the UV change across the pixel. Both paths use the same UV handedness (glTF tangents);
   top-to-bottom image rows do not change the tangent-space green channel's sign. */
mat3 map_frame(vec3 n, vec2 uv)
{
    if (u_maps.w != 0) {
        vec3 t = normalize(v_wtan.xyz - n * dot(n, v_wtan.xyz));
        return mat3(t, cross(n, t) * v_wtan.w, n);
    }
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    vec3 a = cross(dp2, n), b = cross(n, dp1);
    vec3 t = a * duv1.x + b * duv2.x;
    vec3 down = a * duv1.y + b * duv2.y;
    float size = max(dot(t, t), dot(down, down));
    return size > 1e-20 ? mat3(t * inversesqrt(size), down * inversesqrt(size), n) : mat3(vec3(0.0), vec3(0.0), n);
}

bool passes(float a)
{
    float ref = float(u_atest.y);
    switch (u_atest.x) {
    case 0: return false;
    case 1: return true;
    case 2: return a < ref;
    case 3: return a <= ref;
    case 4: return abs(a - ref) < 0.5;
    case 5: return a >= ref;
    case 6: return a > ref;
    default: return abs(a - ref) >= 0.5;
    }
}

int alpha_address(int p, int size, int mode)
{
    if (mode == 1) return clamp(p,0,size-1);
    int period = mode == 2 ? size*2 : size;
    int at = ((p % period)+period)%period;
    return mode == 2 && at >= size ? period-1-at : at;
}

float alpha_byte(ivec2 p, ivec2 size)
{
    p = ivec2(alpha_address(p.x,size.x,u_alpha_sampler.z),alpha_address(p.y,size.y,u_alpha_sampler.w));
    return floor(texelFetch(u_tex,p,0).a*(u_screenmode == 3 ? 128.0 : 255.0)+0.5);
}

/* Keep hardware RGB filtering. Only alpha within two bytes of a depth cutoff needs full-precision weights:
   rounding the hardware's interpolated alpha can otherwise hide HUB's TV particles behind transparent glass. */
float cutoff_alpha(vec2 uv)
{
    ivec2 size = textureSize(u_tex,0);
    if (u_alpha_sampler.y == 0) return alpha_byte(ivec2(floor(uv*vec2(size))),size);
    vec2 p = uv*vec2(size)-0.5, f = fract(p); ivec2 i = ivec2(floor(p));
    float a = mix(mix(alpha_byte(i,size),alpha_byte(i+ivec2(1,0),size),f.x),
                  mix(alpha_byte(i+ivec2(0,1),size),alpha_byte(i+1,size),f.x),f.y);
    return floor(a);
}

void main()
{
    vec4 c = v_colour;
    if (u_retail != 0 && !nw_hdr) c = clamp(floor(c*128.0+1.0/256.0),0.0,255.0)/128.0;
    vec2 st = v_uv;
    vec2 q = vec2(0.0);
    float thick = 1e9, thin = 0.0;
    if (u_wfx.x != 0) {
        q = (gl_FragCoord.xy - u_surface.xy) / u_surface.zw;
        thick = max(scene_w(q) - v_w, 0.0);
        thin = skin(q, thick);
    }
    if (u_screenmode != 0) {
        /* The pixel's place on the screen, from the top left, as a part of the texture, moved by the waves: the
           game's mapping takes the pixel's top left corner, which softens what it reads by half a pixel. */
        vec2 p = gl_FragCoord.xy - u_surface.xy;
        vec2 f = vec2(p.x - 0.5, u_surface.w - p.y - 0.5) / u_surface.zw;
        st = min(f * u_screen.xy + v_uv, u_screen.zw);
        if (u_screenmode == 2) {
            st = vec2(st.x / u_screen.x, 1.0 - st.y / u_screen.y);
        } else if (u_screenmode == 3) {
            st.y = 1.0 - st.y;
        }
    }
    if (u_wfx.x == 1) {
        /* Refraction by depth: none where the water thins out at a shore, and none from what stands in front of the
           water (a post, Crash's legs), which retail bends in. The ripples bend it too; a skin bends all over. */
        vec3 face = normalize(cross(dFdx(v_local), dFdy(v_local)));
        vec3 ta, tb;
        surface_axes(face, ta, tb);
        vec2 sq = vec2(dot(v_local, ta), dot(v_local, tb));
        vec2 drift = water_drift(sq);
        st += ripples(sq, drift, length(fwidth(sq))) * REFRACT;
        st = mix(q, st, max(clamp(thick / SHORE, 0.0, 1.0), thin));
        float inv = 1.0 / max(v_w, 1e-6);
        vec3 plane = vec3(inv, vec2(dFdx(inv), dFdy(inv)) * u_surface.zw);
        st = water_refraction(q, st, plane, thin);
        if (u_wfx.w != 0) {
            vec3 v = normalize(u_eye.xyz-v_local);
            face = dot(face,v) < 0.0 ? -face : face;
            vec2 slope = ripples(sq,drift,length(fwidth(sq)));
            vec3 n = normalize(face-(ta*slope.x+tb*slope.y)*RIPPLE);
            vec3 ray = reflect(-v,n);
            vec3 world_ray = normalize(mat3(u_world)*ray);
            vec3 environment = mix(vec3(0.08,0.12,0.17),vec3(0.38,0.52,0.65),clamp(world_ray.y*0.5+0.5,0.0,1.0));
            if (u_water_maps.y != 0) environment = textureLod(u_reflection_cube,world_ray,u_water_params.w*u_cube_lod).rgb;
            /* A steep ripple can face away from the eye or send the reflection below the mean surface.
               Such a ray cannot supply visible reflected light; otherwise its Fresnel weight could reach
               one and turn a nearby character into an opaque-looking second silhouette. */
            float facing = dot(n,v);
            float fresnel = facing > 0.0 && dot(ray,face) > 0.0
                ? 0.02+0.98*pow(1.0-clamp(facing,0.0,1.0),5.0) : 0.0;
            vec4 ssr = fresnel > 0.0 ? water_ssr(v_local+face*0.04,ray,face) : vec4(0.0);
            if (nw_hdr) environment = pc_decode(environment);
            vec3 reflected = mix(environment,ssr.rgb,ssr.a);
            /* What shows through is the scene with its fog; the water's own fog must not lie over it twice. */
            vec3 refracted = nw_fog_behind(texture(u_tex,st).rgb);
            if (nw_hdr) {
                /* The screen copy already contains linear radiance. */
                c.rgb = (u_linear_colour != 0 ? c.rgb : pc_decode(c.rgb));
                nw_hdr_written = true;
            }
            c.rgb *= mix(refracted,reflected,clamp(fresnel*u_water_params.z,0.0,1.0));
            st = vec2(0.0); /* the colour has been sampled here */
        }
    }
    if (u_kind == 9) {
        /* Lit: albedo (vertex colour x diffuse x texel, 1 = 0x80 under a full texel) x the light, then the tone. */
        vec3 n = v_wnrm;
        vec3 v = normalize(eye_world() - v_world);
        /* Two-sided: the normal of the side the eye sees (by the triangle's own facing, not the winding). */
        vec3 f = cross(dFdx(v_world), dFdy(v_world));
        f = dot(f, v) < 0.0 ? -f : f;
        n = dot(n,n) > 1e-12 ? normalize(n) : normalize(f);
        n = dot(n, f) < 0.0 ? -n : n;
        /* The material's maps: the normal bent by its normal map, the indirect light dimmed by the occlusion (the
           ORM's red), the emissive colour by its texture added after the light. */
        if (u_maps.x != 0) {
            mat3 frame = map_frame(n, st);
            vec3 m = texture(u_normal_map, st).xyz * 2.0 - 1.0;
            vec3 bent = frame * m;
            n = dot(bent, bent) > 1e-8 ? normalize(bent) : n;
        }
        vec3 orm = u_maps.z != 0 ? texture(u_orm_map, st).rgb : vec3(1.0);
        float occlusion = orm.r;
        vec3 emit = u_emissive * (u_maps.y != 0 ? texture(u_emissive_map, st).rgb : vec3(1.0));
        vec4 t = vec4(128.0 / 255.0, 128.0 / 255.0, 128.0 / 255.0, 1.0);
        if (u_texmode.x != 0) {
            t = u_lod.x > 0.0 ? textureLod(u_tex, st, u_lod.y + u_lod.z * log2(max(v_w, 1e-6))) : texture(u_tex, st);
            if (u_texmode.y != 0) {
                c.a *= t.a * u_texalpha.x;
            }
        }
        if (passes(c.a * 128.0) == (u_atest.z != 0)) {
            discard;
        }
        if (u_pbr.x > 0.5) {
            vec3 base = (u_linear_colour != 0 ? pc_linear_in(c.rgb) : pc_albedo_in(c.rgb)) * pc_albedo_in(t.rgb);
            vec3 reflected = pc_world_shade(v_world,n,v,occlusion,true,base,
                clamp(orm.g*u_pbr.y,0.0,1.0),clamp(orm.b*u_pbr.z,0.0,1.0));
            o_col = vec4(pc_tone_out(pc_light_in(v_emit) * pc_albedo_in(t.rgb) + reflected +
                (u_linear_colour != 0 ? pc_linear_in(emit) : pc_light_in(emit))), c.a);
        } else {
            vec3 light = pc_world_light_occluded(v_world, n, v, occlusion);
            o_col = vec4(pc_tone_out((pc_light_in(v_emit) + (u_linear_colour != 0 ? pc_linear_in(c.rgb) : pc_albedo_in(c.rgb)) * light) * pc_albedo_in(t.rgb) +
                                     pc_light_in(emit)), c.a);
        }
        return;
    }
    if (nw_hdr) {
        if (u_linear_colour == 0 && !nw_hdr_written) c.rgb = pc_scene_colour_in(c.rgb, u_texmode.x != 0);
    } else if (u_linear_colour != 0) c.rgb = pc_encode(c.rgb);
    if (u_texmode.x != 0) {
        if (!(u_wfx.x == 1 && u_wfx.w != 0)) {
            vec4 t = u_lod.x > 0.0 ? textureLod(u_tex, st, u_lod.y + u_lod.z * log2(max(v_w, 1e-6))) : texture(u_tex, st);
            if (u_screenmode >= 2) t.rgb = nw_fog_behind(t.rgb); /* the frame's copy: fogged already */
            if (u_retail != 0 && !nw_hdr) t.rgb = floor(t.rgb*255.0)/255.0;
            if (nw_hdr && !(u_screenmode == 2 || (u_screenmode == 3 && nw_hdr_texture))) t.rgb = pc_decode(t.rgb);
            c.rgb *= t.rgb;
            if (u_texmode.y != 0) {
                if (u_alpha_sampler.x != 0 && (u_screenmode == 3 || u_texalpha.x > 1.5) &&
                    abs(c.a*t.a*u_texalpha.x*128.0-float(u_atest.y)) < 2.0)
                    c.a = floor(c.a*cutoff_alpha(st))/128.0;
                else if (u_retail != 0 && u_screenmode == 3) c.a = floor(c.a*floor(t.a*128.0+0.5))/128.0;
                else if (u_retail != 0 && u_texalpha.x > 1.5) c.a = floor(c.a*floor(t.a*255.0))/128.0;
                else c.a *= t.a * u_texalpha.x;
            }
        }
    } else {
        /* Untextured, the game's colour shows as written: 0x80 is mid grey. Only a texture reads 0x80 as 1. */
        if (u_linear_colour == 0 && !nw_hdr) c.rgb *= 128.0 / 255.0;
    }
    if (u_wfx.x == 1) {
        /* What is deep down, darker. */
        c.rgb *= mix(1.0, 0.72, 1.0 - exp(-thick / DEEP));
    } else if (u_wfx.x == 2 && u_texmode.x != 0) {
        /* The surface: thin over the shallows (the bottom shows), its own colour deep down, more of it at a
           glancing angle (Fresnel), soft at the shores with foam along them, the sun glinting on its relief. A skin
           keeps the level's own surface all over, with its ripples and glints, and no foam. */
        float deep = 1.0 - exp(-thick / DEEP);
        vec2 e = 1.0 / vec2(textureSize(u_tex, 0));
        float h = luma(texture(u_tex, st).rgb);
        /* The surface's own facing (a waterfall stands upright), toward the eye, tilted by the texture's relief. */
        vec3 v = normalize(u_eye.xyz - v_local);
        vec3 face = normalize(cross(dFdx(v_local), dFdy(v_local)));
        face = dot(face, v) < 0.0 ? -face : face;
        vec3 tilt = vec3((h - luma(texture(u_tex, st + vec2(e.x, 0.0)).rgb)) * BUMP, 0.0,
                         (h - luma(texture(u_tex, st + vec2(0.0, e.y)).rgb)) * BUMP);
        /* The ripples: procedural, drifting with the texture's scroll (a river) or the wind (still water). */
        vec3 ta, tb;
        surface_axes(face, ta, tb);
        vec2 sq = vec2(dot(v_local, ta), dot(v_local, tb));
        vec2 slope = ripples(sq, flow_on_surface(v_uv, sq)+water_drift(sq), length(fwidth(sq)));
        tilt -= (ta * slope.x + tb * slope.y) * RIPPLE;
        vec3 n = normalize(face + tilt - face * dot(face, tilt));
        float fresnel = 0.02 + 0.98 * pow(1.0 - max(dot(n, v), 0.0), 5.0);
        float a = c.a * mix(0.45, 1.0, max(deep, thin));
        a = min(a * (1.0 + 0.6 * fresnel), 1.0); /* the level's own surface, a little more of it edge-on */
        float band = (1.0 - smoothstep(0.0, FOAM, thick)) * (1.0 - thin);
        float foam = band * smoothstep(0.45, 0.8, h + 0.3 * band);
        c.rgb = mix(c.rgb, vec3(1.0), foam * 0.8);
        float shore = max(smoothstep(0.0, SHORE, thick), thin);
        a = max(a * shore, foam * smoothstep(0.0, 0.04, thick) * 0.85);
        if (u_wfx.y != 0) {
            vec3 hv = normalize(u_sun.xyz + v);
            vec3 glint = (nw_hdr ? pc_decode(u_suncol.rgb) : u_suncol.rgb) * pow(max(dot(n, hv), 0.0), 120.0) * (0.3 + fresnel) * shore * 1.5;
            float a2 = clamp(a + max(glint.r, max(glint.g, glint.b)), 0.0, 1.0);
            c.rgb = a2 > 0.0 ? (c.rgb * a + glint) / a2 : c.rgb;
            a = a2;
        }
        c.a = a;
        if (u_wfx.z != 0) {
            c = vec4(clamp(thick / 4.0, 0.0, 1.0), fresnel, max(foam, thin * 0.5), 1.0); /* NUWORLD_WATER=debug */
        }
    }
    if (passes(c.a * 128.0) == (u_atest.z != 0)) {
        discard;
    }
    if (u_retail != 0 && !nw_hdr) c.rgb = floor(c.rgb*255.0)/255.0;
    o_col = vec4(nw_hdr ? nw_hdr_output(c.rgb) : min(c.rgb, vec3(1.0)), c.a);
}
