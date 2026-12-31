/* The title's meteor (gfx/meteor.c): the rock (instance 0) and the chips flying behind it, the same shape smaller, each
   with a place and a tumble of its own. */
layout(location = 0) in vec3 a_at;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in float a_hollow;
uniform mat4 u_lv;
uniform vec4 u_at;   /* the rock's middle, radius */
uniform vec4 u_dir;  /* its heading, speed */
uniform mat3 u_turn; /* its axes in the world */
uniform vec4 u_sun;  /* toward the light; seconds since it set out */
out vec3 v_normal;
out vec3 v_rock;
out float v_hollow;
float unit(float n) { return fract(sin(n * 12.9898) * 43758.5453); }
void main() {
    vec3 at = a_at, normal = a_normal, middle = u_at.xyz;
    float size = u_at.w;
    if (gl_InstanceID > 0) {
        float k = float(gl_InstanceID), a = u_sun.w * (5.0 + 6.0 * unit(k)) + k, c = cos(a), s = sin(a);
        mat3 own = mat3(c, s, 0.0, -s, c, 0.0, 0.0, 0.0, 1.0);
        at = own * at.yzx;
        normal = own * normal.yzx;
        vec3 side = normalize(cross(u_dir.xyz, vec3(0.31, 0.86, 0.41))), up = cross(side, u_dir.xyz);
        float round = 6.2832 * unit(k + 7.0), wide = 0.5 + 0.8 * unit(k + 3.0);
        middle += size * (-u_dir.xyz * (1.3 + 1.7 * k + unit(k + 5.0) + 0.7 * u_sun.w) +
                          (side * cos(round) + up * sin(round)) * wide);
        size *= 0.10 + 0.13 * unit(k + 11.0);
    }
    v_normal = u_turn * normal;
    v_rock = a_at;
    v_hollow = a_hollow;
    gl_Position = u_lv * vec4(middle + u_turn * at * size, 1.0);
}
