/* Material colour helpers. HDR materials return linear radiance; exposure and the display curve
   run once over the composed scene in present.frag.glsl. Alpha is never gamma encoded. */
const float PC_GAMMA = 2.2;

bool pc_tone_on()
{
    return nw_hdr;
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

/* Linear radiance is preserved until the scene-wide display pass. */
vec3 pc_tone_out(vec3 c)
{
    return pc_tone_on() ? nw_hdr_output(max(c, vec3(0.0))) : min(c, vec3(1.0));
}

/* Legacy scene colours use 128 as white when modulating a texture, but 255 when
   drawn without one. Normalize those display units before the colour transfer. */
vec3 pc_scene_colour_in(vec3 c, bool textured)
{
    return pc_decode(c * (textured ? 1.0 : 128.0 / 255.0));
}
