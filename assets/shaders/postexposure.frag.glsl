uniform sampler2D u_source; /* last mip of log luminance */
uniform sampler2D u_previous;
uniform vec4 u_limits; /* key, minimum EV, maximum EV, adaptation weight */
uniform bool u_reset;
out vec4 o_col;
void main()
{
    float average = texelFetch(u_source, ivec2(0), 7).r;
    float target = clamp(log2(u_limits.x) - average, u_limits.y, u_limits.z);
    float previous = texelFetch(u_previous, ivec2(0), 0).r;
    float adapted = u_reset ? target : mix(previous, target, u_limits.w);
    o_col = vec4(clamp(adapted,u_limits.y,u_limits.z), 0.0, 0.0, 1.0);
}
