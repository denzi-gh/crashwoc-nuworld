/* A PC model's part as a flat shape (src/gfx/modelpc.c nw_modelpc_silhouette): the heroes in the door against the
   light, drawn into their mask. The same value the old meshes' silhouettes write. */
out vec4 o_col;

void main()
{
    o_col = vec4(1.0, 1.0, 1.0, 0.25);
}
