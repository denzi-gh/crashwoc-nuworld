/* The title's meteor (gfx/meteor.c): its trail. White-hot behind the rock, then fire, then a wide dusty rose smoke,
   torn at its edges, that stays where it was left and thins away. Premultiplied: the fire adds, the smoke covers. */
in vec3 v_way;
in vec2 v_trail;
out vec4 colour;
float unit(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }
float noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(unit(i), unit(i + vec2(1, 0)), f.x), mix(unit(i + vec2(0, 1)), unit(i + vec2(1, 1)), f.x), f.y);
}
void main() {
    float age = v_trail.y, behind = max(v_way.y, 0.0);
    float puff = noise(vec2(v_way.z * 0.22, v_way.x * 0.7 + 9.0)) * 0.65 + noise(vec2(v_way.z * 0.6, v_way.x * 1.7)) * 0.35;
    float x = abs(v_trail.x) * (1.0 + (0.5 - puff) * (0.3 + 0.9 * age));
    float begun = smoothstep(-0.6, 1.4, v_way.y); /* none ahead of the rock */
    float smoke = smoothstep(1.0, 0.1, x * mix(1.55, 1.05, sqrt(age))) * begun;
    smoke *= pow(1.0 - age, 1.5) * mix(1.0, 0.45 + puff, 0.4 + 0.5 * age);
    vec3 dust = mix(vec3(0.95, 0.62, 0.48), vec3(0.50, 0.36, 0.46), smoothstep(0.0, 0.6, age));
    float fire = exp(-v_way.x * v_way.x * mix(1.1, 2.6, min(behind / 14.0, 1.0))) * exp(-behind * 0.13) * begun;
    vec3 hot = mix(vec3(1.0, 0.36, 0.08), vec3(1.0, 0.93, 0.70), smoothstep(0.35, 0.95, fire));
    float r2 = v_way.x * v_way.x + v_way.y * v_way.y;
    vec3 glow = vec3(1.0, 0.45, 0.16) * exp(-r2 * 0.75) * 0.8; /* round the rock */
    glow *= smoothstep(1.0, 0.7, abs(v_trail.x)) * smoothstep(-2.6, -1.6, v_way.y);
    colour = vec4(dust * smoke * 0.72 + hot * fire * (0.6 + 0.6 * puff) + glow, smoke * 0.55);
}
