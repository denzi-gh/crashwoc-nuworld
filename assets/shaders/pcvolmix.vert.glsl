/* The irradiance volume weighed again (gfx/pcvolume.c): one triangle over a slice of the grid, an instance a slice. */
out int v_slice;
void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    v_slice = gl_InstanceID;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
