/* A PC scene mesh's shadow depth (scenepcdepth.vert.glsl): a cut-out material (an alpha test) keeps its holes. */
in vec2 v_uv;
uniform sampler2D u_tex;
uniform int u_cutout;     /* 1: keep where the texel's alpha, in the game's units, reaches u_aref */
uniform float u_aref;     /* 0x80 = 1, as the game's ALPHA_1 */
uniform float u_texalpha; /* the texture's alpha scale: alpha (0-1) x this is 1 at 0x80 */

void main()
{
    if (u_cutout != 0 && texture(u_tex, v_uv).a * u_texalpha * 128.0 < u_aref) {
        discard;
    }
}
