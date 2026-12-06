/* The irradiance volume weighed again (gfx/pcvolume.c): each instance's triangle goes to its own layer of the
   volume's textures, so that the whole grid is one draw. */
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
in int v_slice[];
flat out int g_slice;
void main()
{
    for (int i = 0; i < 3; i++) {
        gl_Layer = v_slice[0];
        g_slice = v_slice[0];
        gl_Position = gl_in[i].gl_Position;
        EmitVertex();
    }
    EndPrimitive();
}
