/* NuWorld's particle effects (src/gfx/pcptl.c): the texture through the hardware's filtering times the effect's
   colour, the alpha test as discard. Writes colour and alpha in 0-1, alpha 1 being the game's 0x80, colour 1 a texel
   at full under a 0x80 colour. */
in vec2 v_uv;
in vec4 v_col;
out vec4 o_col;

uniform sampler2D u_tex;
uniform ivec4 u_texmode; /* x textured, y its alpha counts, z an RGBA image (alpha 255 = 1) */
uniform ivec4 u_atest;   /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                            7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels */

bool passes(float a)
{
    float ref = float(u_atest.y);
    switch (u_atest.x) {
    case 0: return false;
    case 1: return true;
    case 2: return a < ref;
    case 3: return a <= ref;
    case 4: return abs(a - ref) < 0.5;
    case 5: return a >= ref;
    case 6: return a > ref;
    default: return abs(a - ref) >= 0.5;
    }
}

void main()
{
    vec4 c = v_col;
    if (u_texmode.x != 0) {
        vec4 t = texture(u_tex, v_uv);
        c.rgb *= t.rgb;
        if (u_texmode.y != 0) {
            c.a *= u_texmode.z != 0 ? t.a : t.a * (255.0 / 128.0);
        }
    } else {
        c.rgb *= 128.0 / 255.0;
    }
    if (passes(c.a * 128.0) == (u_atest.z != 0)) {
        discard;
    }
    o_col = vec4(min(c.rgb, vec3(1.0)), c.a);
}
