/* The level under a moving object's shadow (src/gfx/pcshadow.c): multiplies what the level drew there towards the
   level's shadow colour. pcshadow.glsl comes before this from the loader. */
in vec3 v_world;
out vec4 o_col;

uniform vec3 u_shadow_colour;

void main()
{
    float visible = shadow_visibility(v_world);
    if (visible > 0.995) {
        discard;
    }
    o_col = vec4(mix(u_shadow_colour, vec3(1.0), visible), 1.0);
}
