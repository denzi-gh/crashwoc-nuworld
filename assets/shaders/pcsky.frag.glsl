/* A level's sky (docs/formats/sky.md, gfx/pcsky.c): the gradient along each fragment's ray in the world, and the
   sun's disc and halo in the colour the level's lights give the sun. After pctone.glsl. */
in vec2 v_ndc;
out vec4 o_col;

uniform mat4 u_inv;      /* clip space to the world */
uniform vec3 u_zenith;   /* linear */
uniform vec3 u_horizon;
uniform vec3 u_ground;
uniform float u_power;
uniform vec4 u_sun_dir;  /* towards the sun; w its radius in radians, 0 no disc */
uniform vec4 u_sun_col;  /* the lights' sun (their units); a the halo's strength */

void main()
{
    vec4 a = u_inv * vec4(v_ndc, -1.0, 1.0), b = u_inv * vec4(v_ndc, 1.0, 1.0);
    vec3 d = normalize(b.xyz / b.w - a.xyz / a.w);
    float u = pow(min(abs(d.y), 1.0), u_power);
    vec3 c = pc_linear_in(mix(u_horizon, d.y >= 0.0 ? u_zenith : u_ground, u));
    if (u_sun_dir.w > 0.0) {
        float r = u_sun_dir.w;
        float angle = acos(clamp(dot(d, normalize(u_sun_dir.xyz)), -1.0, 1.0));
        float edge = max(fwidth(angle), 1e-6); /* the angle a pixel covers: the rim over one pixel */
        float disc = 1.0 - smoothstep(r - 0.5 * edge, r + 0.5 * edge, angle);
        float halo = u_sun_col.a * (1.0 - smoothstep(r, 4.0 * r, angle));
        vec3 sun = pc_light_in(u_sun_col.rgb);
        c = mix(c + sun * halo, sun, disc);
    }
    o_col = vec4(pc_tone_out(c), 1.0);
}
