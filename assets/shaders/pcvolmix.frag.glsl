/* The irradiance volume weighed again for the sky as it is now (gfx/pcvolume.c): a slice of the grid a layer, a
   probe a pixel. A probe is its four vec4s as baked; a response is what one colour of the sky gave the probe, as
   (a, bx, by, bz); the colour's change since the bake times its response goes on top. The validity (a's alpha) and
   the premultiplication stay the bake's. */
uniform sampler3D u_probe0; /* a.rgb, w */
uniform sampler3D u_probe1; /* bx.rgb */
uniform sampler3D u_probe2; /* by.rgb */
uniform sampler3D u_probe3; /* bz.rgb */
uniform sampler3D u_response0; /* the zenith's */
uniform sampler3D u_response1; /* the horizon's */
uniform sampler3D u_response2; /* the ground's */
uniform sampler3D u_response3; /* the sun's */
uniform vec3 u_change[4];      /* each colour now, less the bake's */
flat in int g_slice;
layout(location = 0) out vec4 o_a;
layout(location = 1) out vec4 o_bx;
layout(location = 2) out vec4 o_by;
layout(location = 3) out vec4 o_bz;
void main()
{
    ivec3 at = ivec3(ivec2(gl_FragCoord.xy), g_slice);
    vec4 r0 = texelFetch(u_response0, at, 0), r1 = texelFetch(u_response1, at, 0);
    vec4 r2 = texelFetch(u_response2, at, 0), r3 = texelFetch(u_response3, at, 0);
    vec4 a = texelFetch(u_probe0, at, 0), bx = texelFetch(u_probe1, at, 0);
    vec4 by = texelFetch(u_probe2, at, 0), bz = texelFetch(u_probe3, at, 0);
    o_a = vec4(a.rgb + u_change[0] * r0.x + u_change[1] * r1.x + u_change[2] * r2.x + u_change[3] * r3.x, a.a);
    o_bx = vec4(bx.rgb + u_change[0] * r0.y + u_change[1] * r1.y + u_change[2] * r2.y + u_change[3] * r3.y, bx.a);
    o_by = vec4(by.rgb + u_change[0] * r0.z + u_change[1] * r1.z + u_change[2] * r2.z + u_change[3] * r3.z, by.a);
    o_bz = vec4(bz.rgb + u_change[0] * r0.w + u_change[1] * r1.w + u_change[2] * r2.w + u_change[3] * r3.w, bz.a);
}
