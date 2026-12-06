/* The scene's irradiance volume (src/gfx/pcvolume.h): four RGBA16F 3D textures, a probe's four vec4s, premultiplied
   by its validity. Probes sit on the grid's corners: texel centres, so the hardware's trilinear filter is the lookup. */
uniform sampler3D u_volume0; /* a.rgb, w */
uniform sampler3D u_volume1; /* bx.rgb */
uniform sampler3D u_volume2; /* by.rgb */
uniform sampler3D u_volume3; /* bz.rgb */
uniform vec4 u_volume_grid;  /* origin, 1 / cell */
uniform vec4 u_volume_size;  /* probes along x, y, z; w 1 when the volume lights */

/* The linear irradiance at world position p for the world normal n; false where the volume says nothing (outside
   it, or inside geometry), and then the level's ambient stays. */
bool pc_volume(vec3 p, vec3 n, out vec3 e)
{
    e = vec3(0.0);
    if (u_volume_size.w <= 0.0) {
        return false;
    }
    vec3 g = clamp((p - u_volume_grid.xyz) * u_volume_grid.w, vec3(0.0), u_volume_size.xyz - 1.0);
    vec3 uvw = (g + 0.5) / u_volume_size.xyz;
    vec4 a = texture(u_volume0, uvw);
    if (a.w < 1e-4) {
        return false;
    }
    vec3 bx = texture(u_volume1, uvw).rgb, by = texture(u_volume2, uvw).rgb, bz = texture(u_volume3, uvw).rgb;
    e = max((a.rgb + n.x * bx + n.y * by + n.z * bz) / a.w, vec3(0.0));
    return true;
}
