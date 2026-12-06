/* Uka Uka's aura (gfx/ukaaura.c): a halo of magic round his mask, in place of the flat card the disc has there.
   It is worked in the mask's bind space, from the mask's middle: +y is its top, -z its face. The halo is an oval
   round the mask, as the card is, but a solid one: each pixel's glow goes by how near its ray passes that oval, so
   it is the same rim of light from the front, the side and the back. Its edge wanders slowly, a band of light
   travels round it and it breathes. What stands before the ray's nearest point hides it (the mask does), what
   stands just behind takes it softly. */
in vec3 v_ray;
in vec2 v_ndc;
out vec4 o_col;

uniform mat4 u_inv;        /* clip space to the mask's bind space */
uniform vec3 u_eye;        /* the eye in that space */
uniform vec4 u_centre;     /* xyz the mask's middle in that space; w the game's clock, seconds */
uniform vec4 u_half;       /* xyz the mask's half sizes; w the card's opacity, 0 to 1 */
uniform vec4 u_view;       /* the viewport: x, y, width, height */
uniform bool u_wide;       /* the frame is multisampled: its depth at an edge is one sample's */
uniform sampler2D u_depth; /* the frame's depth before the aura, from the viewport's corner */

/* The look. Lengths in the model's units (the mask is 0.47 tall), times in seconds, colours as displayed. */
const vec3 CORE = vec3(0.85, 0.22, 0.04); /* against the mask: the card's orange */
const vec3 BODY = vec3(0.58, 0.05, 0.02); /* the red of most of it */
const vec3 TIPS = vec3(0.28, 0.01, 0.02); /* the dark red its edge fades through */
const float LIGHT = 0.33;    /* how bright it is against the mask */
const float COVER = 0.36;    /* how much it hides of what is behind it there; its edge is light alone */
const float FALL = 1.9;      /* how fast it fades from the mask to its edge (1: evenly; more: sooner) */
const vec3 OVAL = vec3(1.12, 1.07, 1.5); /* the oval it stands round, as times the mask's half sizes */
const float REACH = 0.125;    /* how far past that oval it ends, when still (the card's edge: 0.15) */
const float TALL = 0.15;     /* how much farther it reaches above the mask */
const float WANDER = 0.32;   /* how far its edge strays, out and in */
const float LOBES = 1.7;     /* how many bulges that edge has round the mask (few: an irregular oval) */
const float DRIFT = 0.40;    /* how fast they change */
const float SWEEP = 0.65;    /* how much brighter the band of light that travels round it is */
const float TURN = 0.95;     /* how fast it travels round, radians a second */
const float SHIMMER = 0.32;  /* how much the soft streaks that run outward through it darken it between them */
const float STREAKS = 9.0;   /* how many of them stand round the mask */
const float RUN = 0.28;      /* how fast they run outward */
const float SWELL = 0.09;    /* its breath: how far the edge swells */
const float BREATH = 2.2;    /* and how long a breath takes */
const vec2 BEHIND = vec2(0.03, 0.14); /* how far behind the ray's nearest point a thing takes none of it, and all */
/* Past this nothing shows (gfx/ukaaura.c's AURA_REACH holds it, with the oval's growth past the mask). */
const float LIMIT = REACH * (1.0 + TALL) * (1.0 + WANDER) * (1.0 + SWELL);

float hash(vec3 p)
{
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

/* Smooth noise, 0 to 1, one feature a unit. */
float noise(vec3 p)
{
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec4 near = vec4(hash(i), hash(i + vec3(1.0, 0.0, 0.0)), hash(i + vec3(0.0, 1.0, 0.0)), hash(i + vec3(1.0, 1.0, 0.0)));
    vec4 far = vec4(hash(i + vec3(0.0, 0.0, 1.0)), hash(i + vec3(1.0, 0.0, 1.0)), hash(i + vec3(0.0, 1.0, 1.0)),
                    hash(i + vec3(1.0)));
    vec4 z = mix(near, far, f.z);
    return mix(mix(z.x, z.y, f.x), mix(z.z, z.w, f.x), f.y);
}

/* About how far p (from the mask's middle) is from the oval round the mask; negative inside it. */
float oval_distance(vec3 p)
{
    vec3 r = u_half.xyz * OVAL;
    float k0 = length(p / r), k1 = length(p / (r * r));
    return k0 * (k0 - 1.0) / max(k1, 1e-6);
}

/* The frame's depth at this pixel; at an edge of a multisampled frame the farthest of it and its neighbours, so the
   aura runs up to the mask's outline, not short of it. */
float depth_behind()
{
    ivec2 last = textureSize(u_depth, 0) - 1, at = clamp(ivec2(gl_FragCoord.xy - u_view.xy), ivec2(0), last);
    float d = texelFetch(u_depth, at, 0).r;
    if (u_wide) {
        d = max(d, texelFetch(u_depth, clamp(at + ivec2(1, 0), ivec2(0), last), 0).r);
        d = max(d, texelFetch(u_depth, clamp(at - ivec2(1, 0), ivec2(0), last), 0).r);
        d = max(d, texelFetch(u_depth, clamp(at + ivec2(0, 1), ivec2(0), last), 0).r);
        d = max(d, texelFetch(u_depth, clamp(at - ivec2(0, 1), ivec2(0), last), 0).r);
    }
    return d;
}

void main()
{
    vec3 eye = u_eye - u_centre.xyz;
    vec3 ray = normalize(v_ray);
    /* The ray's nearest point to the oval. Along a line the distance to it only falls, then only rises: the span
       round the point nearest the mask's middle is narrowed onto its lowest. */
    float middle = -dot(eye, ray), span = length(u_half.xyz * OVAL) + LIMIT;
    float from = max(middle - span, 0.0), to = middle + span;
    if (to <= 0.0) {
        discard;
    }
    for (int i = 0; i < 12; i++) {
        float a = mix(from, to, 0.382), b = mix(from, to, 0.618);
        if (oval_distance(eye + ray * a) < oval_distance(eye + ray * b)) {
            to = b;
        } else {
            from = a;
        }
    }
    float along = 0.5 * (from + to);
    vec3 at = eye + ray * along;
    float off = max(oval_distance(at), 0.0);
    if (off >= LIMIT) {
        discard;
    }
    float t = u_centre.w;

    /* What is behind this pixel, along the same ray: the far plane is nothing at all. */
    float d = depth_behind();
    vec4 scene = u_inv * vec4(v_ndc, d * 2.0 - 1.0, 1.0);
    float behind = d >= 1.0 || scene.w <= 0.0 ? 1e9 : dot(scene.xyz / scene.w - u_eye, ray);
    float shown = smoothstep(BEHIND.x, BEHIND.y, behind - along);

    /* Its edge: a little higher over the mask, straying slowly in a few broad bulges, breathing. */
    vec3 dir = normalize(at);
    float stray = noise(dir * LOBES + vec3(0.0, 0.0, t * DRIFT)) * 0.65 + noise(dir * LOBES * 2.1 - t * DRIFT) * 0.35;
    float end = REACH * (1.0 + TALL * max(dir.y, 0.0)) * (1.0 + WANDER * (2.0 * stray - 1.0)) *
                (1.0 + SWELL * sin(t * 6.2831853 / BREATH));
    float heat = clamp(1.0 - off / end, 0.0, 1.0);

    /* Its light: a broad band travels round the mask, soft streaks run outward through it. */
    float round_it = atan(dir.x, dir.y);
    float band = 1.0 + SWEEP * (0.6 * cos(round_it - t * TURN) + 0.4 * cos(2.0 * round_it + t * TURN * 0.7));
    float streak = noise(vec3(round_it * STREAKS / 6.2831853, off * 12.0 - t * RUN * 12.0, t * 0.2));
    float light = band * (1.0 - SHIMMER * (1.0 - streak));

    vec3 colour = mix(mix(TIPS, BODY, smoothstep(0.0, 0.40, heat)), CORE, smoothstep(0.45, 1.0, heat));
    float glow = u_half.w * shown * pow(heat, FALL) * light;

    /* Its colour as the frame holds colours (radiance, or as displayed), under the fog of where the mask is; then
       times its light, the frame behind kept by what the alpha leaves. */
    vec3 c = nw_hdr ? nw_hdr_decode(colour) : colour;
    if (nw_fog_kind != 0) {
        c = mix(c, nw_fog_colour(), clamp(nw_fog_amount(), 0.0, 1.0));
    }
    o_col = vec4(nw_hdr_output(c) * (LIGHT * glow), min(COVER * glow * heat, 1.0));
}
