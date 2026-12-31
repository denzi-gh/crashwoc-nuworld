/* The title's meteor (gfx/meteor.c): grey-brown stone under the title's sun, glowing where it meets its fire. */
uniform vec4 u_dir;
uniform vec4 u_sun;
in vec3 v_normal;
in vec3 v_rock;
in float v_hollow;
out vec4 colour;
float unit(vec3 p) { return fract(sin(dot(p, vec3(12.9898, 78.233, 37.719))) * 43758.5453); }
float noise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec4 a = vec4(unit(i), unit(i + vec3(1, 0, 0)), unit(i + vec3(0, 1, 0)), unit(i + vec3(1, 1, 0)));
    vec4 b = vec4(unit(i + vec3(0, 0, 1)), unit(i + vec3(1, 0, 1)), unit(i + vec3(0, 1, 1)), unit(i + vec3(1, 1, 1)));
    vec4 m = mix(a, b, f.z);
    vec2 n = mix(m.xz, m.yw, f.x);
    return mix(n.x, n.y, f.y);
}
void main() {
    vec3 n = normalize(v_normal);
    float grain = noise(v_rock * 5.0) * 0.6 + noise(v_rock * 13.0) * 0.4;
    vec3 stone = mix(vec3(0.22, 0.17, 0.16), vec3(0.58, 0.47, 0.41), grain) * (1.0 - 0.5 * v_hollow);
    float day = max(dot(n, normalize(u_sun.xyz)), 0.0);
    vec3 c = stone * (0.26 + 1.0 * day);
    float front = clamp(dot(n, u_dir.xyz) * 0.75 + 0.35, 0.0, 1.0);
    c += vec3(1.0, 0.42, 0.10) * front * front * (0.25 + 0.55 * grain); /* the fire ahead of it, on its face */
    c += vec3(1.0, 0.55, 0.18) * smoothstep(0.66, 0.88, grain) * (0.10 + 0.5 * front); /* embers in its grain */
    colour = vec4(min(c, vec3(1.0)), 1.0);
}
