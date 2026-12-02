/* The sun's shadow maps (src/gfx/pcshadow.c): depth only; a cut-out material (an alpha test) keeps its holes. */
in vec2 v_uv;
uniform sampler2D u_tex;
uniform int u_cutout; /* 0 solid; 1 keep where the texel's alpha (0x80 = 1) reaches u_aref; 2 the same, alpha 255 = 1 */
uniform float u_aref;

void main()
{
    if (u_cutout != 0) {
        float a = texture(u_tex, v_uv).a * (u_cutout == 2 ? 128.0 : 255.0);
        if (a < u_aref) {
            discard;
        }
    }
}
