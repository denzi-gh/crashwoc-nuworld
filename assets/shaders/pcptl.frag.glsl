/* NuWorld's particle effects (src/gfx/pcptl.c): the texture through the hardware's filtering times the effect's
   colour, the alpha test as discard. Writes colour and alpha in 0-1, alpha 1 being the game's 0x80, colour 1 a texel
   at full under a 0x80 colour. */
in vec2 v_uv;
flat in vec4 v_col;
out vec4 o_col;

uniform sampler2D u_tex;
uniform ivec4 u_texmode; /* x textured, y its alpha counts, z an RGBA image (alpha 255 = 1) */
uniform vec4 u_rules;    /* x 1: an effect in mode retail, its colour and alpha rounded down to the game's steps;
                            y 1: its texture filtered on the first level, repeating, at full precision */
uniform sampler2D u_depth; /* the frame's depth before the soft sprites */
uniform vec4 u_soft;       /* x the depth (game units) a sprite fades over into what is behind it, 0 hard; zw the
                              viewport's corner, where the depth copy starts */
uniform vec4 u_depthab;    /* a depth's clip z = x * w + y */
uniform ivec4 u_atest;   /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                            7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels */

/* Bilinear in float on the texel steps (the hardware's filter weighs in 8 bits, visible on a sprite many times larger
   than its texels). */
vec4 bilinear(vec2 uv)
{
    ivec2 size = textureSize(u_tex, 0);
    vec2 p = uv * vec2(size) - 0.5;
    ivec2 i = ivec2(floor(p));
    vec2 f = p - floor(p);
    vec4 a = texelFetch(u_tex, i & (size - 1), 0), b = texelFetch(u_tex, (i + ivec2(1, 0)) & (size - 1), 0);
    vec4 c = texelFetch(u_tex, (i + ivec2(0, 1)) & (size - 1), 0), d = texelFetch(u_tex, (i + 1) & (size - 1), 0);
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

/* A window depth as a distance from the eye (clip w); the far plane as very far. */
float distance_of(float d)
{
    float den = d * 2.0 - 1.0 - u_depthab.x;
    return d >= 1.0 || abs(den) < 1e-7 ? 1e9 : u_depthab.y / den;
}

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
    if (u_rules.x != 0.0) {
        /* Mode retail: the effect as the game shows it. Its colour in whole steps of 1/128, times the texel in whole
           steps, rounded down: on many sprites added over each other the losses add up to what the player saw. */
        vec4 cb = floor(v_col * 128.0);
        if (u_texmode.x != 0) {
            vec4 tb = u_rules.y != 0.0 ? floor(bilinear(v_uv) * 255.0 + 1e-3) : floor(texture(u_tex, v_uv) * 255.0 + 0.5);
            c.rgb = floor(cb.rgb * tb.rgb / 128.0) / 255.0;
            c.a = u_texmode.y == 0 ? cb.a / 128.0 :
                  u_texmode.z != 0 ? cb.a * tb.a / (255.0 * 128.0) : floor(cb.a * tb.a / 128.0) / 128.0;
        } else {
            c = vec4(cb.rgb / 255.0, cb.a / 128.0);
        }
    } else if (u_texmode.x != 0) {
        vec4 t = texture(u_tex, v_uv);
        c.rgb *= t.rgb;
        if (u_texmode.y != 0) {
            c.a *= u_texmode.z != 0 ? t.a : t.a * (255.0 / 128.0);
        }
    } else {
        c.rgb *= 128.0 / 255.0;
    }
    if (u_soft.x > 0.0) {
        /* the alpha fades over the last u_soft.x units before the geometry behind the sprite */
        float behind = distance_of(texelFetch(u_depth, ivec2(gl_FragCoord.xy - u_soft.zw), 0).r);
        c.a *= clamp((behind - distance_of(gl_FragCoord.z)) / u_soft.x, 0.0, 1.0);
    }
    if (passes(c.a * 128.0) == (u_atest.z != 0)) {
        discard;
    }
    o_col = vec4(nw_hdr ? c.rgb : min(c.rgb, vec3(1.0)), c.a);
}
