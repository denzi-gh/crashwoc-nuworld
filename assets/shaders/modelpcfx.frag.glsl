/* The port's effect materials on a PC model's part (src/gfx/modelpcfx.c, docs/formats/hgp.md 7): the title logo's
   water, metal and paint, and the glow round them. An effect paints the part itself, in place of its texture and
   the level's lights: it has its own light, from the upper left of the screen. Colour out in 0-1, alpha 1 being the
   game's 0x80, as pclit.frag.glsl writes them. */
in vec3 v_pos;
in vec3 v_nrm;
in vec2 v_uv;
in vec3 v_disc;
in vec4 v_colour; /* the vertex's colour under the game's lights, 1 = 0x80 */
out vec4 o_col;

uniform mat4 u_lv;
uniform int u_light;      /* 1: what the part gives the glow alone (src/gfx/postfx.c) */
uniform vec4 u_fx[4];     /* the effect's sixteen values (gfx/rndr.h nw_rndr_mtl_fx): [0].x its kind */
uniform sampler2D u_tex;
uniform int u_textured;
uniform ivec4 u_atest;    /* x the test (0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater,
                             7 notequal), y the reference (0x80 = 1), z this pass keeps the failing pixels */

#define FADE(lo, hi, x) (1.0 - smoothstep(lo, hi, x))
#define DETAIL_NOISE(p) fx_noise(p, 1000.0)
#define TAU 6.2831853

float fx_hash(vec2 p)
{
    p = fract(p * vec2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return fract((p.x + p.y) * p.x);
}
/* Value noise, periodic in x every per cells. */
float fx_noise(vec2 p, float per)
{
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float x0 = mod(i.x, per), x1 = mod(i.x + 1.0, per);
    return mix(mix(fx_hash(vec2(x0, i.y)), fx_hash(vec2(x1, i.y)), u.x),
               mix(fx_hash(vec2(x0, i.y + 1.0)), fx_hash(vec2(x1, i.y + 1.0)), u.x), u.y);
}
float fx_fbm(vec2 p, float per)
{
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 4; i++) {
        s += a * fx_noise(p, per);
        p = p * 2.0 + vec2(0.0, 7.31);
        per *= 2.0;
        a *= 0.5;
    }
    return s / 0.9375;
}
/* Spiral water at angle a (turns), log radius lr and time t: streaks in x, crests in y.
   Crossfade two flow phases to keep the faster inner water from winding up the pattern. */
vec2 fx_water(float a, float lr, float t)
{
    const float twist = 0.32; /* turns of an arm per e of distance */
    float rho = exp(lr);
    float spin = 0.10 / (rho + 0.15); /* turns a second */
    vec2 h = vec2(0.0);
    for (int k = 0; k < 2; k++) {
        float ph = fract(t / 4.0 + 0.5 * float(k));
        float w = 1.0 - abs(2.0 * ph - 1.0);
        float tt = (ph - 0.5) * 4.0;
        float turn = a + twist * lr - 0.04 * t - spin * tt;
        float in_ = lr + 0.22 * t;
        float streak = fx_fbm(vec2(turn * 18.0, in_ * 3.0 + 11.0 * float(k)), 18.0);
        float warp = fx_fbm(vec2(turn * 5.0 + 3.0, in_ * 1.3 + 7.0 * float(k)), 5.0);
        float crest = 0.5 + 0.5 * sin(TAU * (4.0 * turn + 1.5 * lr) + 5.0 * warp);
        h += w * vec2(streak, pow(crest, 14.0));
    }
    return h;
}
float fx_h1(float n) { return fract(sin(n * 12.9898) * 43758.5453); }
/* Lightning slot k (0-3): intensity, angle in turns, strike number, panel-side flag.
   Vortex and ring share this timing; slot 0 strikes the panel for 0.4 s at t1, waking it. */
vec4 fx_strike(int k, float t, float t1)
{
    if (t < t1) {
        return vec4(0.0);
    }
    if (k == 0 && t < t1 + 0.4) {
        float ph = (t - t1) / 0.4;
        return vec4((1.0 - 0.4 * ph) * (0.7 + 0.3 * step(0.25, fx_h1(floor(t * 30.0)))), -0.38, -7.0, 1.0);
    }
    float fk = float(k);
    float p = 1.6 + 0.45 * fk, u = (t + fk * 0.53) / p;
    float cyc = floor(u), ph = u - cyc, dur = 0.32 / p;
    float on = step(fx_h1(cyc * 7.0 + fk), 0.7) * step(ph, dur);
    float flick = step(0.3, fx_h1(floor(t * 24.0) + fk * 13.0));
    float panel = k < 2 ? 1.0 : 0.0;
    float a0 = panel > 0.5 ? -0.46 + 0.16 * fx_h1(cyc * 3.0 + fk) : fx_h1(cyc * 5.0 + fk + 0.5);
    return vec4(on * flick * (1.0 - 0.5 * ph / max(dur, 1e-3)), a0, cyc, panel);
}
/* How much the bolts that reach the panel (slots 0 and 1) flare it: up at once, then down softly. */
float fx_panel_strike(float t, float t1)
{
    float flare = t < t1 ? 0.0 : FADE(0.1, 0.8, t - t1);
    for (int k = 0; k < 2 && t >= t1; k++) {
        float fk = float(k), p = 1.6 + 0.45 * fk, u = (t + fk * 0.53) / p, cyc = floor(u), s = (u - cyc) * p;
        flare = max(flare, step(fx_h1(cyc * 7.0 + fk), 0.7) * smoothstep(0.0, 0.06, s) * FADE(0.15, 0.8, s));
    }
    return flare;
}
/* The bolts of the vortex (u_fx[2].x): flashing out from the drain across the water, some to the panel's rim. */
float fx_bolts(float t)
{
    float strike = 0.0;
    for (int k = 0; k < 4 && u_fx[2].x > 0.0; k++) {
        vec4 b = fx_strike(k, t, u_fx[3].y);
        if (b.x <= 0.0) {
            continue;
        }
        /* from near the drain out to the rim at the strike's angle, zigzagging across its way, a fork halfway */
        float ae = b.y * TAU;
        vec2 S0 = 0.06 * vec2(cos(ae + 1.2), sin(ae + 1.2)), E = (b.w > 0.5 ? 1.12 : 0.8) * vec2(cos(ae), sin(ae));
        vec2 dir = E - S0;
        float len = length(dir);
        dir /= len;
        vec2 q = v_disc.xy - S0;
        float u = dot(q, dir) / len;
        float side = dir.x * q.y - dir.y * q.x;
        float uc = clamp(u, 0.0, 1.0);
        float zig = (0.09 * (DETAIL_NOISE(vec2(uc * 7.0 + b.z * 3.7, float(k) * 5.1)) - 0.5) +
                     0.035 * (DETAIL_NOISE(vec2(uc * 26.0 + b.z * 1.3, float(k) * 2.3)) - 0.5)) * sin(3.14159 * uc) + 0.08 * uc * (1.0 - uc);
        float d = abs(side - zig) + max(max(-u, u - 1.0), 0.0) * len;
        float fork = 0.0;
        if (u > 0.45 && u < 0.8) {
            float zf = zig + (u - 0.45) * 0.5 + 0.03 * (DETAIL_NOISE(vec2(u * 30.0, b.z)) - 0.5);
            fork = FADE(0.0, 0.006, abs(side - zf)) * FADE(0.6, 0.8, u);
        }
        float lit = FADE(0.002, 0.009, d) + 0.5 * exp(-d * 55.0) + fork;
        strike = max(strike, b.x * lit);
    }
    return strike;
}
/* Title vortex: blue spiral water, foam and debris; fill (0-1) forms it inward from the rim.  */
vec4 fx_vortex(vec4 v)
{
    float t = u_fx[0].y, fill = u_fx[0].z;
    float px = length(fwidth(v_disc.xy)); /* before any pixel leaves */
    if (fill <= 0.0) {
        return vec4(0.0); /* no water yet */
    }
    float a = atan(v_disc.y, v_disc.x) / TAU;
    float rho = length(v_disc.xy);
    float depth = clamp(v_disc.z, 0.0, 1.0); /* 0 the rim, 1 the drain */
    float lr = log(max(rho, 0.01));
    vec2 h = fx_water(a, lr, t);
    /* forming: in from the rim along the arms, foamy and see-through until it settles */
    float edge = 1.0 - fill * 1.4;
    float water = smoothstep(edge, edge + 0.1, 1.0 - depth + 0.25 * (h.x - 0.5));
    if (water <= 0.0) {
        return vec4(0.0);
    }
    /* the slope across and along the arms, for the light */
    const float e = 0.003;
    vec2 ha = fx_water(a + e, lr, t), hr = fx_water(a, lr + 0.02, t);
    vec2 radial = normalize(v_disc.xy + 1e-5), tangent = vec2(-radial.y, radial.x);
    float sa = (ha.x - h.x + 0.4 * (ha.y - h.y)) / (e * TAU * max(rho, 0.05));
    float sr = (hr.x - h.x + 0.4 * (hr.y - h.y)) / (0.02 * max(rho, 0.05));
    vec2 grad = (sa * tangent + sr * radial) * 0.02;
    vec2 light = normalize(vec2(0.5, 0.85)) * u_fx[0].w;
    float lit = clamp(0.5 + dot(grad, light), 0.0, 1.0);
    vec3 deep = vec3(0.03, 0.04, 0.30), blue = vec3(0.06, 0.36, 0.92), pale = vec3(0.42, 0.75, 1.0);
    vec3 col = mix(blue, deep, smoothstep(0.3, 0.97, depth));
    col = mix(col, pale, smoothstep(0.45, 0.85, h.x) * 0.75 * smoothstep(0.04, 0.25, rho));
    col *= 0.6 + 0.8 * lit;
    /* Fade crests near the drain when they become narrower than a pixel. */
    px *= 3.0 / max(rho, 0.01);
    float sharp = smoothstep(0.5, 0.15, px) * smoothstep(0.07, 0.3, rho);
    col = mix(col, vec3(0.9, 0.96, 1.0), clamp(h.y * 0.9, 0.0, 1.0) * mix(1.0, 0.55, depth) * sharp);
    col += vec3(0.85, 0.95, 1.0) * pow(lit, 8.0) * 0.6;
    col = mix(col, vec3(0.62, 0.82, 1.0), smoothstep(0.05, 0.0, depth) * smoothstep(-0.2, 0.6, -v_disc.y) * 0.5);
    col *= mix(0.3, 1.0, smoothstep(0.0, 0.3, rho));
    float rr = 1.0 - depth; /* 0 the drain, 1 the rim */
    /* clouds swept round in it (u_fx[2].w): soft white wisps along the arms */
    float swept = smoothstep(0.2, 0.5, rr) * FADE(0.75, 1.0, rr) * 0.55 * u_fx[2].w;
    float cl = swept > 0.0 ? fx_fbm(vec2(a * 6.0 + 0.35 * lr - 0.05 * t, lr * 1.6 + 0.12 * t), 6.0) : 0.0;
    col = mix(col, vec3(0.9, 0.94, 1.0), smoothstep(0.52, 0.8, cl) * swept);
    /* Splashes (u_fx[3].x): expanding foam and drops toward the panel, lasting about 0.5 s. */
    for (int k = 0; k < 2 && u_fx[3].x > 0.0; k++) {
        float fk = float(k), pr = 3.7 + 1.9 * fk, u = (t + fk * 1.9) / pr;
        float cyc = floor(u), ph = (u - cyc) * pr / 0.6;
        float live = step(ph, 1.0) * step(fx_h1(cyc * 11.0 + fk), 0.75);
        if (live <= 0.0) {
            continue;
        }
        float a0 = 0.49 + 0.07 * (fx_h1(cyc * 3.7 + fk) - 0.5), r0 = 0.42 + 0.22 * fx_h1(cyc * 1.3 + fk);
        vec2 c0 = r0 * vec2(cos(a0 * TAU), sin(a0 * TAU));
        vec2 dv = v_disc.xy - c0;
        /* Spiky foam ring, hollowing as it expands, with drops beyond it. */
        float R = 0.06 + 0.2 * sqrt(ph);
        if (length(dv) >= R * 2.0) {
            continue; /* past its farthest drops (1.6 times its widest spike) */
        }
        float sa = atan(dv.y, dv.x);
        float spike = 0.75 + 0.5 * DETAIL_NOISE(vec2(sa * 2.5 + cyc * 4.0, fk));
        float dd = length(dv) / (R * spike);
        float foam = fx_fbm(dv * 22.0 + vec2(cyc * 3.1, fk * 7.0), 1000.0);
        float body = clamp((1.0 - dd) * 3.0 + (foam - 0.5) * 1.6, 0.0, 1.0);
        float hollow = mix(1.0, smoothstep(0.15, 0.75, dd + (foam - 0.5) * 0.5), smoothstep(0.2, 0.8, ph));
        float crest = body * hollow;
        vec2 cell = floor(dv * 70.0);
        float drop = step(0.9, fx_h1(dot(cell, vec2(17.0, 91.0)) + cyc)) * smoothstep(0.9, 1.05, dd) * FADE(1.2, 1.6, dd);
        float fade = 1.0 - ph * ph;
        col = mix(col, vec3(0.93, 0.97, 1.0), clamp(crest * 1.2 + drop, 0.0, 1.0) * clamp(fade, 0.0, 1.0) * live * u_fx[3].x);
    }
    /* fire (u_fx[2].z): a flickering arm spiralling in */
    float sp = fract(a + 0.22 * lr - 0.085 * t);
    float arm = exp(-pow((sp - 0.5) / 0.04, 2.0)) * smoothstep(0.15, 0.4, rr) * FADE(0.8, 1.0, rr);
    float flame = arm > 0.0005 ? fx_fbm(vec2(a * 30.0 - t * 3.0, lr * 8.0 - t * 2.2), 30.0) : 0.0;
    float fire = arm > 0.0005 ? arm * smoothstep(0.3, 0.75, flame + 0.15) : 0.0;
    col = mix(col, mix(vec3(1.0, 0.32, 0.04), vec3(1.0, 0.85, 0.35), flame), clamp(fire * 1.4, 0.0, 1.0) * u_fx[2].z);
    /* rocks (u_fx[2].y): tumbling in toward the drain, shrinking with the depth */
    for (int i = 0; i < 6 && u_fx[2].y > 0.0; i++) {
        float fi = float(i), pr = 6.0 + 1.3 * fi;
        float ph = fract(t / pr + fi * 0.37);
        float rk = 0.95 - 0.82 * ph;
        float ak = TAU * (fi * 0.27 + ph * 1.7);
        vec2 cpos = rk * vec2(cos(ak), sin(ak));
        float size = 0.05 * (0.35 + 0.65 * rk) * (0.8 + 0.4 * fx_h1(fi));
        vec2 dv = (v_disc.xy - cpos) / size;
        if (dot(dv, dv) >= 1.5) {
            continue; /* past its roughest edge (1.22) */
        }
        float ang = atan(dv.y, dv.x) + t * (0.6 + fi * 0.2);
        float rim = 1.0 + 0.22 * (DETAIL_NOISE(vec2(ang * 1.6 + fi * 9.0, fi)) - 0.5) * 2.0;
        float d = length(dv) / rim;
        float inside = FADE(0.82, 1.0, d) * smoothstep(0.08, 0.25, rk) * FADE(0.9, 0.98, rk);
        if (inside > 0.0) {
            vec3 nr = normalize(vec3(dv / rim, sqrt(max(1.0 - d * d, 0.0)) + 0.2));
            float dl = max(dot(nr, normalize(vec3(0.5, 0.85, 0.7))), 0.0);
            float grain = DETAIL_NOISE(dv * 3.0 + fi * 5.0);
            vec3 rock = vec3(0.32, 0.24, 0.17) * (0.25 + 0.95 * dl) * (0.8 + 0.4 * grain);
            col = mix(col, rock, inside * u_fx[2].y);
        }
    }
    float strike = fx_bolts(t);
    col = mix(col, vec3(0.85, 0.97, 1.0), clamp(strike, 0.0, 1.0) * u_fx[2].x);
    col += vec3(0.2, 0.55, 0.8) * strike * 0.25 * u_fx[2].x;
    float settle = smoothstep(0.55, 1.0, fill);
    col = mix(mix(vec3(0.8, 0.92, 1.0), col, 0.5), col, settle);
    float alpha = water * mix(0.5, 1.0, settle) * min(v.a * (128.0 / 127.0), 1.0);
    return vec4(clamp(col, 0.0, 1.0), alpha);
}
/* The camera in u_lv's space: where its x, y and w rows all vanish. */
vec3 fx_eye()
{
    vec4 r0 = vec4(u_lv[0][0], u_lv[1][0], u_lv[2][0], u_lv[3][0]);
    vec4 r1 = vec4(u_lv[0][1], u_lv[1][1], u_lv[2][1], u_lv[3][1]);
    vec4 r3 = vec4(u_lv[0][3], u_lv[1][3], u_lv[2][3], u_lv[3][3]);
    vec3 c0 = cross(r1.xyz, r3.xyz), c1 = cross(r3.xyz, r0.xyz), c2 = cross(r0.xyz, r1.xyz);
    return -(r0.w * c0 + r1.w * c1 + r3.w * c2) / dot(r0.xyz, c0);
}
/* The pixel's normal, the way to the eye, the screen's right and up across it, a key light from the upper left. */
void fx_frame(out vec3 n, out vec3 v, out vec3 right, out vec3 up, out vec3 key)
{
    v = normalize(fx_eye() - v_pos);
    n = normalize(v_nrm);
    if (dot(n, v) < 0.0) {
        n = -n;
    }
    vec3 rx = vec3(u_lv[0][0], u_lv[1][0], u_lv[2][0]), ry = vec3(u_lv[0][1], u_lv[1][1], u_lv[2][1]);
    right = normalize(rx - dot(rx, v) * v);
    up = normalize(ry - dot(ry, v) * v);
    key = normalize(-0.5 * right + 0.8 * up + 0.6 * v);
}
/* The panel's electricity, its light alone: u_fx[2].x time, .y strength, .z the first strike, which wakes it. A blue
   glow on the frame, sparks where the trailer has them (the model's own lightning is there), arcs that crawl,
   thicker by a spark; the bolts that reach the rim flare it all. */
vec3 fx_electricity()
{
    float et = u_fx[2].x;
    if (u_fx[2].y <= 0.0 || et <= u_fx[2].z + 0.05) {
        return vec3(0.0);
    }
    const vec2 spots[8] = vec2[8](vec2(-0.02, -1.0), vec2(-0.33, -0.96), vec2(-0.75, -0.80), vec2(-0.97, -0.61),
                                  vec2(-1.14, -0.13), vec2(-0.26, -0.58), vec2(-0.72, -0.36), vec2(0.39, -0.70));
    vec2 p = v_pos.yz;
    float e = length(p / vec2(0.955, 0.675)); /* 1 at the vortex's rim */
    float end = FADE(-0.95, -0.82, p.x); /* the frame's upright end, by the meter */
    float mask = FADE(0.4, 0.55, p.x) * FADE(-0.02, 0.12, p.y - 0.1 * end) * smoothstep(0.95, 1.0, e);
    if (mask <= 0.0) {
        return vec3(0.0);
    }
    float boost = fx_panel_strike(et, u_fx[2].z);
    float tq = floor(et * 15.0), tf = smoothstep(0.0, 1.0, et * 15.0 - tq);
    vec3 light = vec3(0.0, 0.15, 0.24) * (0.8 + 0.35 * sin(et * 6.16) + boost);
    light += vec3(0.20, 0.24, 0.24) * end * smoothstep(-0.45, 0.0, p.y); /* paler up there */
    float near = 0.0;
    for (int k = 0; k < 8; k++) {
        float fk = float(k), u = et / (0.75 + 0.11 * fk) + fk * 0.37, cyc = floor(u), ph = u - cyc;
        float on = step(fx_h1(cyc * 3.0 + fk), 0.9) * smoothstep(0.0, 0.15, ph) * FADE(0.45, 0.95, ph);
        on *= 0.55 + 0.45 * mix(fx_h1(tq + fk * 17.0), fx_h1(tq + 1.0 + fk * 17.0), tf);
        vec2 jump = vec2(fx_h1(cyc + fk * 5.0), fx_h1(cyc * 2.0 + fk)) - 0.5;
        float d = length(p - spots[k] - 0.12 * jump);
        light += on * (vec3(0.75, 0.97, 1.0) * exp(-d * d * 900.0) + vec3(0.05, 0.42, 0.85) * exp(-d * 13.0));
        near = max(near, on * exp(-d * 7.0));
    }
    /* two noises sliding across each other: their ridge crawls and forks, never jumps */
    vec2 q = p * 7.0;
    float ridge = abs((DETAIL_NOISE(q + et * vec2(1.7, -1.1)) + 0.5 * DETAIL_NOISE(q * 2.3 + 4.1 - et * vec2(2.6, 3.1))) / 1.5 - 0.5);
    float gate = smoothstep(0.42, 0.68, DETAIL_NOISE(p * 2.5 + et * vec2(1.3, 0.6)) + (boost + near) * 0.45);
    light += vec3(0.55, 0.95, 1.0) * gate * (FADE(0.0, 0.03, ridge) + FADE(0.0, 0.14, ridge) * 0.3) * (0.7 + boost);
    return light * mask * u_fx[2].y * smoothstep(u_fx[2].z + 0.05, u_fx[2].z + 0.3, et);
}
/* Ring metal: sage top faces (model x), teal walls and upper-left bevel highlights.
   u_fx[1].rgb tints it; .w controls the texture's contribution. */
vec4 fx_metal(vec4 c)
{
    vec3 n, v, right, up, key;
    fx_frame(n, v, right, up, key);
    float top = abs(n.x);
    float wu = dot(n, up), wr = dot(n, right);
    float front = clamp(0.5 - 0.5 * dot(v_pos, up), 0.0, 1.0); /* 0 the back of the ring, 1 its front */
    /* the trailer's teal metal (its frames' colours) */
    vec3 topc = mix(vec3(0.40, 0.56, 0.55), vec3(0.30, 0.52, 0.55), front);
    vec3 wall = vec3(0.14, 0.39, 0.47);
    wall = mix(wall, vec3(0.06, 0.50, 0.48), smoothstep(-0.05, -0.45, wu));
    wall = mix(wall, vec3(0.06, 0.20, 0.24), smoothstep(-0.55, -0.95, wu));
    wall = mix(wall, vec3(0.45, 0.72, 0.72), smoothstep(0.1, 0.7, wu));
    wall *= 1.0 + 0.15 * clamp(-wr, 0.0, 1.0); /* lighter turning to the light's side */
    vec3 col = mix(wall, topc, smoothstep(0.55, 0.9, top));
    /* the bevels: between a top and a wall, turned up and to the light */
    float bevel = smoothstep(0.3, 0.55, top) * FADE(0.8, 0.95, top);
    float lit = clamp(dot(n, key) * 1.4 - 0.2, 0.0, 1.0) * smoothstep(-0.1, 0.4, wu);
    col = mix(col, vec3(0.50, 0.78, 0.76), bevel * lit * 0.8);
    /* where on the ring: its plane over the vortex's rim (the model's y z), 1 at the rim, the angle round it */
    vec2 rp = v_pos.yz / vec2(0.955, 0.675);
    float e = length(rp), ang = atan(rp.y, rp.x) / TAU;
    /* contact shadows: the top darkening down into the vortex's lip and toward the ring's outer edge */
    float ao = 1.0 - 0.38 * FADE(1.0, 1.09, e) * smoothstep(0.92, 1.0, e);
    ao *= 1.0 - 0.22 * smoothstep(1.16, 1.3, e) * smoothstep(0.55, 0.9, top);
    /* brushed round the ring: fine streaks along it, a few broad ones */
    float brush = fx_noise(vec2(ang * 24.0, e * 420.0), 24.0) * 0.6 + fx_noise(vec2(ang * 6.0, e * 40.0), 6.0) * 0.4;
    col *= ao * (0.96 + 0.08 * brush);
    float lip = smoothstep(0.9, 1.0, e) * FADE(1.0, 1.06, e) * FADE(0.55, 0.9, top);
    col = mix(col, vec3(0.04, 0.50, 0.49), lip * 0.6);
    /* Studio reflections: a broad horizon band near the key light, a softer band from the right. */
    vec3 r = reflect(-v, n);
    float band = exp(-pow((dot(r, up) - 0.35) / 0.18, 2.0)) * (0.55 + 0.45 * clamp(dot(r, key), 0.0, 1.0));
    band += 0.5 * exp(-pow((dot(r, right) - 0.6) / 0.2, 2.0)) * smoothstep(-0.2, 0.3, dot(r, up));
    col += mix(col, vec3(0.55, 0.82, 0.82), 0.35) * band * 0.45 * (0.85 + 0.3 * brush);
    /* a tight highlight from the key, pale, not white */
    col += vec3(0.50, 0.72, 0.72) * pow(max(dot(r, key), 0.0), 40.0) * 0.5 * ao;
    /* Left softbox: teal on the top and left-facing walls, a pale line on the inner lip. */
    float leftk = smoothstep(0.3, 1.0, -dot(v_pos, right)) * smoothstep(-0.45, 0.15, dot(v_pos, up));
    float facing = max(smoothstep(0.55, 0.9, top), smoothstep(-0.2, -0.7, wr));
    col += vec3(0.08, 0.22, 0.22) * leftk * facing * (0.85 + 0.3 * brush) * u_fx[0].y;
    col += vec3(0.30, 0.48, 0.55) * leftk * smoothstep(0.93, 1.0, e) * FADE(1.0, 1.05, e) * u_fx[0].y;
    /* a polished tube (the exhausts, u_fx[0].w): a teal body, darker beneath, a pale streak along its top */
    if (u_fx[0].w > 0.0) {
        /* Round tube: teal light, dark silhouette, pale streak and sky reflection. */
        float ndv = max(dot(n, v), 0.0);
        float dl = dot(n, key);
        vec3 tube = mix(vec3(0.02, 0.10, 0.11), vec3(0.24, 0.64, 0.62), smoothstep(-0.55, 0.65, dl));
        tube *= 0.5 + 0.65 * smoothstep(0.05, 0.7, ndv);
        float streak = pow(max(dot(n, normalize(v + 0.15 * up - 0.4 * right)), 0.0), 10.0);
        tube = mix(tube, vec3(0.84, 0.95, 0.95), streak * 0.85);
        tube += vec3(0.22, 0.45, 0.46) * exp(-pow((dot(r, up) - 0.3) / 0.15, 2.0)) * 0.6;
        tube += vec3(0.9, 0.97, 0.97) * pow(max(dot(r, key), 0.0), 24.0) * 0.7;
        col = mix(col, tube, u_fx[0].w);
    }
    col *= u_fx[1].rgb;
    if (u_textured != 0) {
        vec3 t = texture(u_tex, v_uv).rgb * (255.0 / 128.0); /* 1 = a texel of 0x80 */
        col *= mix(1.0, dot(t, vec3(0.333)) * 1.6, u_fx[1].w);
    }
    col += fx_electricity();
    float ndv = max(dot(n, v), 0.0);
    col += vec3(0.2, 0.75, 1.0) * pow(1.0 - ndv, 4.0) * u_fx[0].z;
    return vec4(clamp(col, 0.0, 1.0), c.a);
}
/* TITLE.GHG texture 0 down its height (0 top, 1 bottom): yellow, lime, green, sea green, cyan (0-255). */
vec3 fx_wrath_gradient(float t)
{
    const float k[7] = float[7](0.0, 0.19, 0.25, 0.44, 0.69, 0.81, 1.0);
    const vec3 c[7] = vec3[7](vec3(249.0, 243.0, 58.0), vec3(139.0, 253.0, 52.0), vec3(107.0, 255.0, 51.0),
                              vec3(102.0, 223.0, 51.0), vec3(52.0, 205.0, 91.0), vec3(60.0, 204.0, 132.0),
                              vec3(102.0, 204.0, 204.0));
    for (int i = 0; i < 6; i++) {
        if (t <= k[i + 1]) {
            return mix(c[i], c[i + 1], (t - k[i]) / (k[i + 1] - k[i]));
        }
    }
    return c[6];
}
/* Gloss: u_fx[1] lit RGB/rim strength, [2] shadow RGB/glow, [0].zw highlight strength/sharpness.
   [2].w modes: -1 title gradient, -2 height gradient ([0].y half height), -3 vertex colour. */
vec4 fx_gloss(vec4 c)
{
    vec3 n, v, right, up, key;
    fx_frame(n, v, right, up, key);
    float d = max(dot(n, key), 0.0);
    vec3 lit = u_fx[1].rgb, shade = u_fx[2].rgb;
    if (u_fx[2].w == -1.0) {
        /* Measured TITLE.GHG gradient avoids texture seams at UV 1; [0].y flips it for texture 1. */
        float gv = clamp(v_uv.y, 0.0, 1.0);
        gv = u_fx[0].y > 0.5 ? 1.0 - gv : gv;
        vec3 t = fx_wrath_gradient(gv) / 128.0;
        lit = t * u_fx[1].rgb;
        shade = t * u_fx[2].rgb;
    } else if (u_fx[2].w == -2.0) {
        float h = clamp(0.5 + 0.5 * dot(v_pos, up) / u_fx[0].y, 0.0, 1.0);
        lit = mix(u_fx[2].rgb, u_fx[1].rgb, smoothstep(0.1, 0.9, h));
        shade = lit * (u_fx[3].r + u_fx[3].g + u_fx[3].b > 0.0 ? u_fx[3].rgb : vec3(0.25, 0.35, 0.25));
    } else if (u_fx[2].w == -3.0) {
        /* the vertex colour, lit and in shade by [1] and [2] (the Universal letters' faces and chamfers) */
        lit = c.rgb * (128.0 / 255.0) * u_fx[1].rgb;
        shade = c.rgb * (128.0 / 255.0) * u_fx[2].rgb;
    }
    float ndv = max(dot(n, v), 0.0);
    vec3 col = mix(shade, lit, smoothstep(0.0, 0.85, 0.25 + 0.85 * d));
    col = mix(col, shade, FADE(0.12, 0.55, ndv) * 0.6);
    col += lit * pow(1.0 - ndv, 3.0) * u_fx[1].w;
    /* the highlight takes the paint's colour, white only at its heart */
    float sp = pow(max(dot(reflect(-key, n), v), 0.0), u_fx[0].w) * u_fx[0].z;
    col += mix(lit, vec3(1.0), 0.35) * sp;
    if (u_fx[2].w == -1.0) {
        col += lit * u_fx[3].w; /* the letters' pulse */
        /* hidden in the panel's black until the panel wakes (u_fx[3].x 0-1), a white-cyan flash as they come (.y) */
        col = mix(vec3(0.03, 0.035, 0.04), col, u_fx[3].x) + vec3(0.6, 0.95, 1.0) * u_fx[3].y;
    }
    float glow = max(u_fx[2].w, 0.0);
    if (glow > 0.0) {
        /* a lamp: dim between its flashes, a saturated glow lit, hot only at its peak */
        col *= 0.3 + 0.7 * min(glow * 1.5, 1.0);
        col += lit * glow * 0.5 + vec3(1.0, 0.45, 0.3) * max(glow - 0.5, 0.0) * 0.7;
    }
    return vec4(clamp(col, 0.0, 1.0), c.a);
}

/* What a part gives the glow (src/gfx/postfx.c): its own light and no paint, black where it only hides what is
   behind it: the vortex's bolts, the ring's electricity, a lamp's glow (u_fx[3]), the letters as they come and pulse. */
vec3 fx_light()
{
    if (u_fx[0].x == 1.0) {
        return u_fx[2].x > 0.0 && length(v_disc.xy) < 1.2 ? vec3(0.25, 0.6, 0.9) * fx_bolts(u_fx[0].y) * u_fx[2].x * u_fx[0].z : vec3(0.0);
    }
    if (u_fx[0].x == 2.0) {
        return fx_electricity() * vec3(1.1, 1.3, 1.9) + u_fx[3].rgb;
    }
    if (u_fx[2].w >= 0.0) {
        return u_fx[3].rgb;
    }
    if (u_fx[2].w == -1.0) {
        float gv = clamp(v_uv.y, 0.0, 1.0);
        vec3 lit = fx_wrath_gradient(u_fx[0].y > 0.5 ? 1.0 - gv : gv) / 128.0 * u_fx[1].rgb;
        return lit * u_fx[3].x * (0.25 + u_fx[3].w) + vec3(0.6, 0.95, 1.0) * u_fx[3].y;
    }
    return vec3(0.0);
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
    int fx = int(u_fx[0].x);
    vec4 c = v_colour;
    if (u_light != 0) {
        o_col = vec4(fx_light(), 1.0);
        return;
    }
    if (fx == 1) {
        c = fx_vortex(c);
    } else if (fx == 2) {
        c = fx_metal(c);
    } else {
        c = fx_gloss(c);
    }
    /* The water makes its own alpha, which no test cuts; what has not come yet leaves no depth, so the earth's glow and
       clouds, drawn later, show through the ring. */
    if (fx == 1 && c.a <= 0.0) {
        discard;
    }
    if ((fx == 1 || passes(c.a * 128.0)) == (u_atest.z != 0)) {
        discard;
    }
    o_col = c;
}
