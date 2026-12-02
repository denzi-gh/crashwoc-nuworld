/* NuWorld's particle effects (src/gfx/pcptl.c): one sprite an instance, six vertices. A particle moves as the game
   moves it, p0 + v0 t + g t^2; its sprite's corners and colour come from the effect's look at its age (64 steps over
   its life, the corners blended from one step to the next), placed on the screen as the game's particle program
   places them: the corners added before the divide, so a sprite keeps its size whatever the camera's zoom. */
layout(location = 0) in vec4 a_pos; /* position, birth time */
layout(location = 1) in vec4 a_tex; /* velocity, ages a second (64 / life) */
out vec2 v_uv;
out vec4 v_col;

uniform mat4 u_lv;
uniform vec4 u_sprite;     /* xy: GS units to clip space; zw: 1/16 texel to texture space */
uniform vec4 u_head;       /* y the gravity, w the time */
uniform uvec4 u_uv[2];     /* the texture rectangle's corners in 1/16 texel, as the game's list holds them */
uniform vec4 u_corner[96]; /* 64 ages: v0 x y, v1 x y, v2 x y */
uniform vec4 u_colour[64]; /* 64 ages: r g b a, 1 = the game's 0x80 */

vec2 corner(int age, int k)
{
    int n = age * 6 + k * 2;
    return vec2(u_corner[n >> 2][n & 3], u_corner[(n + 1) >> 2][(n + 1) & 3]);
}

void main()
{
    const int strip[6] = int[6](0, 1, 2, 1, 2, 3);
    int c = strip[gl_VertexID];
    float t = u_head.w - a_pos.w;
    float age = a_tex.w * t;
    if (t < 0.0 || age > 62.9) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    int i = int(age) & 63, j = min(i + 1, 63);
    float f = age - float(int(age));
    vec2 offset = mix(corner(i, (c & 1) != 0 ? 2 : 0), corner(j, (c & 1) != 0 ? 2 : 0), f);
    if (c >= 2) {
        offset += mix(corner(i, 1), corner(j, 1), f);
    }
    vec3 p = a_pos.xyz + a_tex.xyz * t + vec3(0.0, u_head.y * t * t, 0.0);
    gl_Position = u_lv * vec4(p, 1.0);
    gl_Position.xy += offset * u_sprite.xy;
    const ivec2 uv[4] = ivec2[4](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
    uvec4 corners = u_uv[uv[c].x];
    uvec2 st = uv[c].y == 0 ? corners.xy : corners.zw;
    v_uv = vec2(st & 0x3FFFu) * u_sprite.zw;
    v_col = u_colour[i];
}
