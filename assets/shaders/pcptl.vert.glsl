/* NuWorld's particle effects (src/gfx/pcptl.c): one sprite an instance, six vertices. A particle moves as the game
   moves it, p0 + v0 t + g t^2; its sprite's corners and colour come from the effect's look at its age (64 steps over
   its life, the corners blended from one step to the next), placed on the screen as the game's particle program
   places them: the corners added before the divide, so a sprite keeps its size whatever the camera's zoom. An effect
   in mode pc may show a flipbook (PTL 18): its rectangle a grid of cells, one cell a sprite at a time; and (PTL 19)
   give each particle its own size, angle, spin and colour, the colour blended between ages. */
layout(location = 0) in vec4 a_pos; /* position, birth time */
layout(location = 1) in vec4 a_tex; /* velocity, ages a second (64 / life) */
out vec2 v_uv;
flat out vec4 v_col; /* one colour a sprite, never interpolated: 64 must stay 64 */

uniform mat4 u_lv;
uniform vec4 u_sprite;     /* xy: GS units to clip space; zw: 1/16 texel to texture space */
uniform vec4 u_head;       /* y the gravity, w the time */
uniform uvec4 u_uv[2];     /* the texture rectangle's corners in 1/16 texel, as the game's list holds them */
uniform vec4 u_corner[96]; /* 64 ages: v0 x y, v1 x y, v2 x y */
uniform vec4 u_colour[64]; /* 64 ages: r g b a, 1 = the game's 0x80 */
uniform vec4 u_flip;       /* cols, rows, frames (0 no flipbook), frames a second (0 once over the life) */
uniform vec4 u_rules;      /* z 1: a random first frame; w 1: coordinates on 16 bits (an effect's own image) */
uniform vec4 u_vary[2];    /* PTL 19: size factor from, to; first angle from, to | spin from, to; 1 either way; colour:
                              0 a step an age, 1 blended, 2 blended and towards u_colour2 */
uniform vec4 u_wobble;     /* the corners' wobble: x amplitude (widened), x cycles, y amplitude, y cycles */
uniform vec4 u_colour2[64];

const float TAU = 6.28318530717958647692;

/* A particle's own number from its birth and its place, one stream a use (salt): the same particle, the same values,
   every frame. */
uint particle_hash(uint salt)
{
    uvec4 b = floatBitsToUint(a_pos);
    uint h = b.w ^ (b.x * 0x9E3779B9u) ^ (b.y * 0x85EBCA6Bu) ^ (b.z * 0xC2B2AE35u) ^ (salt * 0x27D4EB2Du);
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

vec2 corner(int age, int k)
{
    int n = age * 6 + k * 2;
    return vec2(u_corner[n >> 2][n & 3], u_corner[(n + 1) >> 2][(n + 1) & 3]);
}

void main()
{
    const int strip[6] = int[6](0, 1, 2, 1, 2, 3);
    int c = strip[gl_VertexID];
    float t = u_head.w - a_pos.w;
    float age = a_tex.w * t;
    if (t < 0.0 || age > 62.9) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    int i = int(age) & 63, j = min(i + 1, 63);
    float f = age - float(int(age));
    vec2 offset = mix(corner(i, (c & 1) != 0 ? 2 : 0), corner(j, (c & 1) != 0 ? 2 : 0), f);
    if (c >= 2) {
        offset += mix(corner(i, 1), corner(j, 1), f);
    }
    if (u_vary[1].w > 0.0 && (u_vary[0] != vec4(1.0, 1.0, 0.0, 0.0) || u_vary[1].xy != vec2(0.0))) {
        /* PTL 19: the sprite turned and sized as this particle's own, its wobble kept out of both; in GS units with x
           unwidened, where the angle curve turns it */
        vec2 wob = mix(wobble_at(float(i) / 64.0), wobble_at(float(j) / 64.0), f);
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
        int frame = u_flip.w > 0.0 ? int(floor(t * u_flip.w)) : min(int(age * u_flip.z / 64.0), frames - 1);
        if (u_rules.z != 0.0) {
            frame += int(particle_hash(0u) % uint(frames));
        }
        frame %= frames;
        vec2 lo = vec2(u_uv[0].xy & mask), hi = vec2(u_uv[1].zw & mask);
        vec2 cell = vec2(float(frame % cols), float(frame / cols));
        tex = lo + ((tex - lo) + (hi - lo) * cell) / u_flip.xy;
    }
    v_uv = tex * u_sprite.zw;
    vec4 col = u_colour[i];
    if (u_vary[1].w > 0.0) {
        /* PTL 19: the colour at the particle's exact age, and its own point towards the second colour */
        col = mix(u_colour[i], u_colour[j], f);
        if (u_vary[1].w > 1.0) {
            col.rgb = mix(col.rgb, mix(u_colour2[i].rgb, u_colour2[j].rgb, f), particle_random(5u));
        }
    }
    v_col = col;
}
