/* Linear light, exposure and the tone curve (src/gfx/pctone.h, docs/lgt-spec.md, paragraph 7, phase 5). Colours in
   the game's units go in through pc_light_in or pc_albedo_in, linear values (the irradiance volume) through
   pc_linear_in; the lit colour goes out through pc_tone_out. With u_tone.x 0 every function leaves the game's units as
   they are, and pc_tone_out only clamps at 1: the look of before. */
uniform vec4 u_tone; /* x 1 on, y exposure as a factor, z where the curve starts to bend (linear light) */

const float PC_GAMMA = 2.2;

bool pc_tone_on()
{
    return u_tone.x > 0.5;
}

/* Display to linear. Past 1 the excess is intensity and stays linear: 2 0 0 is twice 1 0 0. */
vec3 pc_decode(vec3 c)
{
    float m = max(max(c.r, c.g), max(c.b, 1.0));
    return pow(max(c / m, vec3(0.0)), vec3(PC_GAMMA)) * m;
}

/* Linear to display, the inverse of pc_decode. */
vec3 pc_encode(vec3 c)
{
    float m = max(max(c.r, c.g), max(c.b, 1.0));
    return pow(max(c / m, vec3(0.0)), vec3(1.0 / PC_GAMMA)) * m;
}

/* A light's colour (colour x intensity, game units) in the space shaders light in. */
vec3 pc_light_in(vec3 c)
{
    return pc_tone_on() ? pc_decode(c) : c;
}

/* A texel's or a vertex colour's factor in the space shaders light in. */
vec3 pc_albedo_in(vec3 c)
{
    return pc_tone_on() ? pc_decode(c) : c;
}

/* A linear value (the irradiance volume) in the space shaders light in. */
vec3 pc_linear_in(vec3 c)
{
    return pc_tone_on() ? c : pc_encode(c);
}

/* The lit colour, for the display. The curve is straight up to u_tone.z and then bends to white, on the brightest
   channel: s + (1 - s)(1 - exp(-(x - s) / (1 - s))), with the slope of 1 where it starts. */
vec3 pc_tone_out(vec3 c)
{
    if (!pc_tone_on()) {
        return min(c, vec3(1.0));
    }
    c = max(c * u_tone.y, vec3(0.0));
    float m = max(max(c.r, c.g), c.b), s = u_tone.z;
    if (m > s) {
        float t = s + (1.0 - s) * (1.0 - exp(-(m - s) / (1.0 - s)));
        c *= t / m;
    }
    return pow(c, vec3(1.0 / PC_GAMMA));
}
