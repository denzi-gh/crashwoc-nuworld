uniform sampler2D u_surf;
uniform vec4 u_rect;
uniform int u_level;
uniform vec4 u_tone;
uniform sampler2D u_bloom, u_exposure;
uniform int u_post_mask;
uniform vec4 u_post_rect; /* visible scene x/y/width/height */
uniform float u_bloom_strength;
in vec2 v_pos;
out vec4 o_col;
vec3 texel(ivec2 p)
{
    return texelFetch(u_surf, clamp(p, ivec2(u_rect.xy), ivec2(u_rect.zw) - 1), u_level).rgb;
}
void main()
{
    vec2 p = v_pos - 0.5;
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i);
    o_col = vec4(mix(mix(texel(i), texel(i + ivec2(1, 0)), f.x),
                     mix(texel(i + ivec2(0, 1)), texel(i + ivec2(1, 1)), f.x), f.y), 1.0);
    if (u_tone.x > 0.5) {
        float exposure=u_tone.y;
        if ((u_post_mask & 2)!=0) exposure*=exp2(texelFetch(u_exposure,ivec2(0),0).r);
        vec3 radiance=o_col.rgb;
        if ((u_post_mask & 1)!=0) {
            vec2 uv=(v_pos-u_post_rect.xy)/u_post_rect.zw;
            if(all(greaterThanEqual(uv,vec2(0))) && all(lessThanEqual(uv,vec2(1))))
                radiance+=texture(u_bloom,uv).rgb*u_bloom_strength;
        }
        vec3 c = max(radiance * exposure, vec3(0));
        float m=max(max(c.r,c.g),c.b), s=clamp(u_tone.z,0.0,0.9999);
        if(m>s) c *= (s+(1.0-s)*(1.0-exp(-(m-s)/(1.0-s))))/m;
        o_col=vec4(pow(c,vec3(1.0/2.2)),texelFetch(u_surf,ivec2(v_pos),0).a);
    }
}
