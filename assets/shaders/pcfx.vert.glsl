/* The screen effects' geometry (gfx/pcfx.c): the whole view as one triangle, or the haze's grid, each node drawn
   where the field moves it and carrying the point of the frame it shows. */
layout(location = 0) in vec4 a_node; /* where it is drawn and what it shows, the frame's pixels */
out vec2 v_ndc;
out vec2 v_src;

uniform vec2 u_size; /* the frame's pixels */
uniform int u_grid_on;

void main()
{
    if (u_grid_on != 0) {
        v_ndc = vec2(a_node.x / u_size.x * 2.0 - 1.0, 1.0 - a_node.y / u_size.y * 2.0);
        v_src = a_node.zw;
    } else {
        vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
        v_ndc = p * 2.0 - 1.0;
        v_src = vec2(0.0);
    }
    gl_Position = vec4(v_ndc, 1.0, 1.0);
}
