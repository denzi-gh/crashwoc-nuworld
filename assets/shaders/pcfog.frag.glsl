/* A level's fog (docs/formats/sky.md, gfx/pcsky.c): over what the frame has drawn, by the depth each pixel holds.
   Cosine fog takes the view depth, exponential fog the distance from the camera; the blend is the target's own
   (linear light with HDR, display values without). After pctone.glsl. */
in vec2 v_ndc;
out vec4 o_col;

uniform sampler2D u_depth; /* the target's depth, texel for pixel */
uniform mat4 u_inv;        /* clip space to the world */
uniform vec3 u_colour;     /* linear */
uniform vec4 u_range;      /* near, far, opacity, density */
uniform vec3 u_clear;      /* 1: the level clears its fog (cosine only): at half or more from the view depth y on,
                              none up to z where it would pass half */
uniform vec4 u_map;        /* the frame's depth: z scale and offset (view depth z is at zscale / z + zoffset of
                              2^23 - 1 steps, larger nearer); the model (1 cosine, 2 exponential, 3 the game's
                              cosine); 1: fog the sky */

/* The cosine from near to far. The game's own (u_map.z 3) is held in the game's steps on an 8-bit frame, as
   pc_fog_steps holds the product: the curve in 128, whole only from far on. */
float pc_fog_cosine(float q)
{
    float a = 0.5 * (1.0 - cos(3.14159265358979 * clamp(q, 0.0, 1.0)));
    return u_map.z == 3.0 && !nw_hdr ? floor(floor(a * 128.0 + 1.0 / 65536.0) * 510.0 / 256.0) / 255.0 : a;
}

/* Opacity times the curve, as the game multiplies them: both in whole steps, the product in 128ths. */
float pc_fog_steps(float opacity, float a)
{
    float o = floor(opacity * 16384.0 / 255.0 + 1.0 / 64.0);
    return min(floor(o * floor(a * 255.0 + 0.5) / 128.0 + 1.0 / 1024.0), 255.0) / 128.0;
}

void main()
{
    float d = texelFetch(u_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (d >= 1.0 && u_map.w == 0.0) {
        discard; /* nothing drew here: the sky's, left alone unless the profile says otherwise */
    }
    float a;
    if (u_map.z == 2.0) {
        vec4 at = u_inv * vec4(v_ndc, d * 2.0 - 1.0, 1.0);
        vec3 eye = u_inv[2].xyz / u_inv[2].w;
        a = 1.0 - exp(-u_range.w * distance(at.xyz / at.w, eye));
    } else {
        float z = u_map.x / max((1.0 - d) * 8388607.0 - u_map.y, 1e-6);
        a = pc_fog_cosine((z - u_range.x) / (u_range.y - u_range.x));
        if (u_clear.x > 0.5) {
            if (a < 128.0 / 255.0 && z >= u_clear.y) {
                a = 128.0 / 255.0;
            } else if (a >= 128.0 / 255.0 && z <= u_clear.z) {
                a = 0.0;
            }
        }
    }
    vec3 f = pc_tone_out(pc_linear_in(u_colour));
    float k = u_range.z * a;
    if (u_map.z == 3.0 && !nw_hdr) {
        k = pc_fog_steps(u_range.z, a);
        /* The game's blend drops the fraction of what it lays; the target's own rounds it. Half a step less of the
           fog's colour drops it too, wherever the fog has that much to give. */
        if (k > 0.0) {
            f = max(f - (0.5 - 1.0 / 256.0) / 255.0 / k, vec3(0.0));
        }
    }
    o_col = vec4(f, k);
}
