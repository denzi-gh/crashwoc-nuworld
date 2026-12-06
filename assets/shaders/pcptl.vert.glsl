/* NuWorld's particle effects (src/gfx/pcptl.c): one sprite an instance, six vertices. A particle moves as the game
   moves it, p0 + v0 t + g t^2; its sprite's corners and colour come from samples of the effect's curves over
   its life, the corners blended from one sample to the next, placed on the screen as the game's particle program
   places them: the corners added before the divide, so a sprite keeps its size whatever the camera's zoom. An effect
   in mode pc may show a flipbook: its rectangle a grid of cells, one cell a sprite at a time; and
   give each particle its own size, angle, spin and colour, the colour blended between ages; and take the
   level's lights at each particle's place; and leave a trail of copies of itself, each later than the one
   before and fainter, and repeat in a box round the camera. */
layout(location = 0) in vec4 a_pos; /* position, birth time */
layout(location = 1) in vec4 a_tex; /* velocity, lifetime units per second (64 / life) */
out vec2 v_uv;
flat out vec4 v_col; /* one colour per sprite */

uniform mat4 u_lv;
uniform vec4 u_sprite;     /* xy: GS units to clip space; zw: 1/16 texel to texture space */
uniform vec4 u_head;       /* y the gravity, w the time */
uniform uvec4 u_uv[2];     /* the texture rectangle's corners in 1/16 texel, as the game's list holds them */
uniform samplerBuffer u_curves; /* packed corners, RGBA, then optional alternate RGBA */
uniform ivec2 u_curve_table; /* first texel and samples per curve */
uniform vec4 u_flip;       /* cols, rows, frames (0 no flipbook), frames a second (0 once over the life) */
uniform vec4 u_rules;      /* z 1: a random first frame; w 1: coordinates on 16 bits (an effect's own image) */
uniform vec4 u_vary[2];    /* size factor from, to; first angle from, to | spin from, to; 1 either way; colour:
                              0 a step an age, 1 blended, 2 blended and towards the alternate colour */
uniform vec4 u_wobble;     /* the corners' wobble: x amplitude (widened), x cycles, y amplitude, y cycles */
uniform vec4 u_lit;        /* x how much of the light (0 unlit), y the points, z 1 linear light, w exposure */
uniform samplerBuffer u_lit_lights; /* frame 0-3, ambient 4, sun and zones 5-7 and 8-10, points 11-26, cones 27-34 */
uniform vec4 u_trail;      /* x the copies following each particle, y the seconds between two */
uniform vec4 u_repeat;     /* xyz the box round the camera the particles repeat in, w 1 on */

const float TAU = 6.28318530717958647692;
const float LIFE_AGE_SCALE = 64.0; /* particle data and flipbooks use this lifetime scale */

/* A particle's own number from its birth, its place and its velocity (a burst's particles share the first two), one
   stream a use (salt): the same particle, the same values, every frame. Mode pc's only. */
uint particle_hash(uint salt)
{
    uvec4 b = floatBitsToUint(a_pos);
    uvec3 v = floatBitsToUint(a_tex.xyz);
    uint h = b.w ^ (b.x * 0x9E3779B9u) ^ (b.y * 0x85EBCA6Bu) ^ (b.z * 0xC2B2AE35u) ^ (salt * 0x27D4EB2Du) ^
             (v.x * 0x165667B1u) ^ (v.y * 0xD3A2646Cu) ^ (v.z * 0xFD7046C5u);
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    return h ^ (h >> 16);
}

/* 0 to 1, a particle's own */
float particle_random(uint salt)
{
    return float(particle_hash(salt) >> 8) * (1.0 / 16777216.0);
}

vec2 wobble_at(float t)
{
    return vec2(u_wobble.x * sin(TAU * u_wobble.y * t), u_wobble.z * sin(TAU * u_wobble.w * t));
}

/* A colour of light in the space the light adds up in: linear when the level's tone is on (pctone.glsl's
   pc_decode), the game's units otherwise. */
vec3 lit_in(vec3 c)
{
    if (u_lit.z < 0.5) {
        return c;
    }
    float m = max(max(c.r, c.g), max(c.b, 1.0));
    return pow(max(c / m, vec3(0.0)), vec3(2.2)) * m;
}

/* The eye in the particles' space, from the local x view matrix (as pclit.frag.glsl finds it). */
vec3 lit_eye()
{
    vec4 r0 = vec4(u_lv[0][0], u_lv[1][0], u_lv[2][0], u_lv[3][0]);
    vec4 r1 = vec4(u_lv[0][1], u_lv[1][1], u_lv[2][1], u_lv[3][1]);
    vec4 r3 = vec4(u_lv[0][3], u_lv[1][3], u_lv[2][3], u_lv[3][3]);
    vec3 c0 = cross(r1.xyz, r3.xyz), c1 = cross(r3.xyz, r0.xyz), c2 = cross(r0.xyz, r1.xyz);
    return -(r0.w * c0 + r1.w * c1 + r3.w * c2) / dot(r0.xyz, c0);
}

vec3 lit_world(vec3 p)
{
    return p.x * texelFetch(u_lit_lights, 0).xyz + p.y * texelFetch(u_lit_lights, 1).xyz +
           p.z * texelFetch(u_lit_lights, 2).xyz + texelFetch(u_lit_lights, 3).xyz;
}

/* The light at a particle's centre p (its own space), as a factor of its colour: a particle has no surface, so it
   faces the eye and takes each light half-wrapped round it (a light behind it still gives a little, from the side),
   ambient whole. The same lights as an object there (pclit.frag.glsl): the sun, two zones, points and spots with
   their falloff and cone; no specular, no shadows. */
vec3 lit_factor(vec3 p)
{
    vec3 w = lit_world(p);
    vec3 n = normalize(lit_world(lit_eye()) - w + vec3(0.0, 0.0, 1e-9));
    vec3 light = lit_in(texelFetch(u_lit_lights, 4).rgb);
    for (int i = 0; i < 3; i++) {
        vec3 l = normalize(texelFetch(u_lit_lights, 5 + i).xyz + vec3(0.0, 0.0, 1e-9));
        light += lit_in(texelFetch(u_lit_lights, 8 + i).rgb) * (0.5 + 0.5 * dot(n, l));
    }
    for (int i = 0; i < int(u_lit.y); i++) {
        vec4 lp = texelFetch(u_lit_lights, 11 + 2 * i), lc = texelFetch(u_lit_lights, 12 + 2 * i);
        vec4 cone = texelFetch(u_lit_lights, 27 + i);
        vec3 l = lp.xyz - w;
        float d = length(l);
        float x = clamp(d * lp.w, 0.0, 1.0);
        float f = lc.w > 0.5 ? 1.0 - x : (1.0 - x * x) * (1.0 - x * x);
        l /= max(d, 1e-4);
        float k = clamp(dot(-l, cone.xyz) - cone.w, 0.0, 1.0);
        f *= k * k * (3.0 - 2.0 * k);
        light += lit_in(lc.rgb) * f * (0.5 + 0.5 * dot(n, l));
    }
    if (u_lit.z > 0.5) {
        light = pow(max(light * u_lit.w, vec3(0.0)), vec3(1.0 / 2.2)); /* back to the display's units */
    }
    return mix(vec3(1.0), light, u_lit.x);
}

vec2 corner(int age, int k)
{
    int n = age * 6 + k * 2;
    vec4 pair = texelFetch(u_curves, u_curve_table.x + (n >> 2));
    return (n & 2) != 0 ? pair.zw : pair.xy;
}

void main()
{
    const int strip[6] = int[6](0, 1, 2, 1, 2, 3);
    int c = strip[gl_VertexID];
    /* the instances of a particle are its copies, the last of its trail first so the particle is drawn last */
    int copies = 1 + int(u_trail.x);
    int copy = copies - 1 - gl_InstanceID % copies;
    float t = u_head.w - a_pos.w - float(copy) * u_trail.y;
    float life_age = a_tex.w * t;
    if (t < 0.0 || life_age > 62.9) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    int curve_samples = u_curve_table.y;
    float curve_age = life_age * (float(curve_samples) / LIFE_AGE_SCALE);
    int last_sample = curve_samples - 1;
    int i = clamp(int(curve_age), 0, last_sample), j = min(i + 1, last_sample);
    float f = fract(curve_age);
    vec2 offset = mix(corner(i, (c & 1) != 0 ? 2 : 0), corner(j, (c & 1) != 0 ? 2 : 0), f);
    if (c >= 2) {
        offset += mix(corner(i, 1), corner(j, 1), f);
    }
    if (u_vary[1].w > 0.0 && (u_vary[0] != vec4(1.0, 1.0, 0.0, 0.0) || u_vary[1].xy != vec2(0.0))) {
        /* the sprite turned and sized as this particle's own, its wobble kept out of both; in GS units with x
           unwidened, where the angle curve turns it */
        /* Remove the wobble baked at these two curve sample positions before transforming the sprite. */
        vec2 wob = mix(wobble_at(float(i) / float(curve_samples)), wobble_at(float(j) / float(curve_samples)), f);
        vec2 o = offset - wob;
        o.x /= 640.0 / 256.0;
        float spin = mix(u_vary[1].x, u_vary[1].y, particle_random(3u));
        if (u_vary[1].z != 0.0 && particle_random(4u) < 0.5) {
            spin = -spin;
        }
        float a = mix(u_vary[0].z, u_vary[0].w, particle_random(2u)) + spin * t;
        float k = mix(u_vary[0].x, u_vary[0].y, particle_random(1u));
        float ca = cos(a), sa = sin(a);
        o = k * vec2(o.x * ca + o.y * sa, -o.x * sa + o.y * ca);
        o.x *= 640.0 / 256.0;
        offset = o + wob;
    }
    vec3 p = a_pos.xyz + a_tex.xyz * t + vec3(0.0, u_head.y * t * t, 0.0);
    if (u_repeat.w > 0.0) {
        /* the box's copy of the particle that is nearest the camera, the box centred on it */
        vec3 e = lit_eye();
        p = e + mod(p - e + 0.5 * u_repeat.xyz, u_repeat.xyz) - 0.5 * u_repeat.xyz;
    }
    gl_Position = u_lv * vec4(p, 1.0);
    gl_Position.xy += offset * u_sprite.xy;
    const ivec2 uv[4] = ivec2[4](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
    uvec4 corners = u_uv[uv[c].x];
    uvec2 st = uv[c].y == 0 ? corners.xy : corners.zw;
    uint mask = u_rules.w != 0.0 ? 0xFFFFu : 0x3FFFu;
    vec2 tex = vec2(st & mask);
    if (u_flip.z > 0.0) {
        /* the cell of this frame: the rectangle cut in cols x rows, read left to right, top to bottom */
        int frames = int(u_flip.z), cols = int(u_flip.x);
        int frame = u_flip.w > 0.0 ? int(floor(t * u_flip.w)) :
                                     min(int(life_age * u_flip.z / LIFE_AGE_SCALE), frames - 1);
        if (u_rules.z != 0.0) {
            frame += int(particle_hash(0u) % uint(frames));
        }
        frame %= frames;
        vec2 lo = vec2(u_uv[0].xy & mask), hi = vec2(u_uv[1].zw & mask);
        vec2 cell = vec2(float(frame % cols), float(frame / cols));
        tex = lo + ((tex - lo) + (hi - lo) * cell) / u_flip.xy;
    }
    v_uv = tex * u_sprite.zw;
    int colour_start = u_curve_table.x + curve_samples * 3 / 2; /* six corner floats per sample */
    vec4 col = texelFetch(u_curves, colour_start + i);
    if (u_vary[1].w > 0.0) {
        /* the colour at the particle's exact age, and its own point towards the second colour */
        col = mix(col, texelFetch(u_curves, colour_start + j), f);
        if (u_vary[1].w > 1.0) {
            int alternate_start = colour_start + curve_samples;
            vec3 alternate = mix(texelFetch(u_curves, alternate_start + i).rgb,
                                 texelFetch(u_curves, alternate_start + j).rgb, f);
            col.rgb = mix(col.rgb, alternate, particle_random(5u));
        }
    }
    if (u_lit.x > 0.0) {
        col.rgb *= lit_factor(p);
    }
    if (copy > 0) {
        col.a *= 1.0 - float(copy) / float(copies); /* a trail's copies fade, the last the faintest */
    }
    v_col = col;
}
