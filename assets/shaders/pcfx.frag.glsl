/* The frame's screen effects (gfx/pcfx.h, docs/render-surfaces.md): the blur under the fog, the haze, the candles'
   haze and the glows in the scene's depth. Each reads the scene as it stood before the pass, colour and depth, texel
   for pixel, and writes the pixel whole: no blend, nothing read from the target it draws into. With HDR the scene is
   radiance and is weighed as radiance, as the target's own blend weighs the game's passes there; display colours
   are decoded first. */
in vec2 v_ndc;
in vec2 v_src; /* haze, candles: the point of the frame the grid shows here */
out vec4 o_col;

uniform int u_pass;        /* 0 blur, 1 haze, 2 candles, 3 glow */
uniform sampler2D u_scene; /* linear filter, clamped */
uniform sampler2D u_depth;
uniform sampler2D u_mask;  /* candles: alpha */
uniform vec4 u_view;       /* the view in the target: x, top, pixels of the target to one of the frame across, down */
uniform vec2 u_size;       /* the frame's pixels */
uniform vec4 u_ramp;       /* the fog's: near, far, and the frame's depth: z scale, z offset */
uniform vec3 u_clear;      /* 1: the level clears its fog; the depth its floor starts at; the depth its cut ends at */
uniform vec4 u_weight;     /* blur: weight, shift. haze: opacity, 1 by the fog, the depth it starts at */
uniform vec3 u_tint;       /* blur, haze: display factor. glow: its colour, display */
uniform vec4 u_ellipse;    /* glow: centre and radii, the frame's pixels */
uniform vec4 u_sphere;     /* glow: far side, depth through, the depth nearer scene hides it at (0 none), mode */
uniform vec4 u_alpha;      /* glow: strength, base, at the centre, at the rim */

const float TOP = 255.0 / 128.0; /* the most the game's blends weigh by */

/* The pixel in the frame's own pixels: x right, y down. */
vec2 frame_at()
{
    return vec2((gl_FragCoord.x - u_view.x) / u_view.z, (u_view.y - gl_FragCoord.y) / u_view.w);
}

/* The view depth the scene holds at this pixel; where nothing drew, past everything. */
float depth_at(ivec2 px)
{
    float z = (1.0 - texelFetch(u_depth, px, 0).r) * 8388607.0 - u_ramp.w;
    return z > 1e-6 ? u_ramp.z / z : 1e30;
}

/* The game's fog by depth, 0 to 1. */
float ramp(float z)
{
    /* The fog's curve and, on an 8-bit frame, its steps (pcfog.frag.glsl's pc_fog_cosine). */
    float a = 0.5 * (1.0 - cos(3.14159265358979 * clamp((z - u_ramp.x) / (u_ramp.y - u_ramp.x), 0.0, 1.0)));
    if (!nw_hdr) {
        a = floor(floor(a * 128.0 + 1.0 / 65536.0) * 510.0 / 256.0) / 255.0;
    }
    if (u_clear.x > 0.5) {
        if (a < 128.0 / 255.0 && z >= u_clear.y) {
            a = 128.0 / 255.0;
        } else if (a >= 128.0 / 255.0 && z <= u_clear.z) {
            a = 0.0;
        }
    }
    return a;
}

/* The scene at a point of the frame, kept inside the view. */
vec3 scene_at(vec2 fp)
{
    fp = clamp(fp, vec2(0.5), u_size - 0.5);
    vec2 px = vec2(u_view.x + fp.x * u_view.z, u_view.y - fp.y * u_view.w);
    return texture(u_scene, px / vec2(textureSize(u_scene, 0))).rgb;
}

/* A display factor over a scene colour. On the display's own levels the product drops its fraction, as the game's
   does: a tint a shade under 1 takes a whole level off every colour, which a weight of two doubles. That is the
   look of the levels' haze, and no rounding gives it. */
vec3 tinted(vec3 c, vec3 tint)
{
    if (nw_hdr) {
        return c * pow(tint, vec3(2.2));
    }
    return min(floor(floor(c * 255.0 + 0.5) * tint + 1.0 / 1024.0) / 255.0, vec3(1.0));
}

/* What a pass adds to the pixel, on the display's own levels: towards the darker one, as the game's blends go. */
vec3 step_of(vec3 d)
{
    return nw_hdr ? d : floor(d * 255.0 + 1.0 / 1024.0) / 255.0;
}

/* The frame moved by the haze's field: what the grid shows at this pixel. The frame's border stays where it is. */
vec3 moved(vec2 fp)
{
    bool border = fp.x < 4.0 || fp.x > u_size.x - 4.0 || fp.y < 3.0 || fp.y > u_size.y - 3.0;
    return scene_at(border ? fp : v_src);
}

/* A weight the fog gives, on the display's own levels: the game holds it in a byte, 128 for one, and a weight under
   one such step is none (a level whose blur weighs a sixtieth blurs only where its fog is thickest). */
float weight_of(float k)
{
    return nw_hdr ? k : floor(k * 128.0 + 1.0 / 1024.0) / 128.0;
}

void put(vec3 c)
{
    o_col = vec4(nw_hdr ? nw_hdr_output(max(c, vec3(0.0))) : clamp(c, vec3(0.0), vec3(1.0)), 1.0);
}

void main()
{
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec2 fp = frame_at();
    vec3 cd = texelFetch(u_scene, px, 0).rgb;
    if (u_pass == 0) {
        float k = min(weight_of(u_weight.x * ramp(depth_at(px))), TOP);
        if (k <= 0.0) {
            discard;
        }
        put(cd + step_of((tinted(scene_at(fp + vec2(u_weight.y, 0.0)), u_tint) - cd) * k));
    } else if (u_pass == 1) {
        float z = depth_at(px);
        float k = min(weight_of(u_weight.x * (u_weight.y > 0.5 ? ramp(z) : 1.0)), TOP);
        if (z < u_weight.z || k <= 0.0) {
            discard; /* nearer than the fog starts the scene keeps still */
        }
        put(cd + step_of((tinted(moved(fp), u_tint) - cd) * k));
    } else if (u_pass == 2) {
        float k = texelFetch(u_mask, px, 0).a;
        if (k <= 0.0) {
            discard;
        }
        put(cd + step_of((moved(fp) - cd) * k));
    } else {
        int mode = int(u_sphere.w);
        float r = length((fp - u_ellipse.xy) / u_ellipse.zw);
        float z = depth_at(px);
        if ((r > 1.0 && mode != 1) || (u_sphere.z > 0.0 && z < u_sphere.z)) {
            discard;
        }
        /* Through the sphere from its far side: nothing there, most a little before the middle, nothing again
           towards the near side. */
        float t = clamp((u_sphere.x - z) * 256.0 / u_sphere.y, 0.0, 256.0);
        t = t * t / 1024.0 + 0.75 * t;
        t = max(t >= 192.0 ? (255.0 - t) * 2.0 : t * (2.0 / 3.0), 0.0);
        float g = 0.5 * (1.0 - cos(6.28318530717959 * t / 256.0));
        float a = min((u_alpha.y + u_alpha.x * g) * mix(u_alpha.z, u_alpha.w, min(r, 1.0)), TOP);
        vec3 c = nw_hdr ? nw_hdr_decode(u_tint) : u_tint;
        put(mode == 1 ? c + cd * a : mode == 2 ? cd + c * a : cd + (cd - c) * a);
    }
}
