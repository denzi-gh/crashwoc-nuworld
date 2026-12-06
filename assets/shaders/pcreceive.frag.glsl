/* The level under a moving object's shadow (src/gfx/pcshadow.c): multiplies what the level drew there towards the
   level's shadow colour. pcshadow.glsl comes before this from the loader.

   Where the scene has its fog already (gfx/gl.h, nw_gl_fog) the shadow darkens what the fog left of the level, not
   the fog before it: the target's blend then takes two colours, what multiplies the scene (o_mul) and the fog the
   multiplying took away, given back (o_col). */
in vec3 v_world;
layout(location = 0, index = 0) out vec4 o_col;
layout(location = 0, index = 1) out vec4 o_mul;

uniform vec3 u_shadow_colour;

void main()
{
    float visible = shadow_visibility(v_world);
    if (visible > 0.995) {
        discard;
    }
    vec3 m = mix(u_shadow_colour, vec3(1.0), visible);
    if (nw_fog_kind == 0) {
        o_col = vec4(m, 1.0);
        o_mul = o_col;
        return;
    }
    m = nw_hdr ? nw_hdr_decode(m) : m;
    o_mul = vec4(m, 1.0);
    vec3 back = nw_fog_colour() * nw_fog_amount() * (vec3(1.0) - m);
    o_col = vec4(nw_hdr ? nw_hdr_output(back) : back, 1.0);
}
