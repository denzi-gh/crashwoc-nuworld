/* A fixed 128x128 stratified grid, four samples per cell. Allocation padding and UI are excluded. */
uniform sampler2D u_source;
uniform ivec4 u_rect;
in vec2 v_uv;
out vec4 o_col;
float meter(vec2 uv)
{
    ivec2 p = u_rect.xy + ivec2(uv * vec2(u_rect.zw));
    p = clamp(p, u_rect.xy, u_rect.xy + u_rect.zw - 1);
    vec3 c = max(texelFetch(u_source, p, 0).rgb, vec3(0.0));
    return log2(max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 1e-4));
}
void main()
{
    vec2 d = vec2(0.25 / 128.0);
    float l = (meter(v_uv-d) + meter(v_uv+d) + meter(v_uv+vec2(d.x,-d.y)) +
               meter(v_uv+vec2(-d.x,d.y))) * 0.25;
    o_col = vec4(l, 0.0, 0.0, 1.0);
}
