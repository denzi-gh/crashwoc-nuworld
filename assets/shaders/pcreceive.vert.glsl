/* The level receiving moving objects' shadows (src/gfx/pcshadow.c): its draw again, at the same place as the legacy
   path put it (u_lv), with its world position for the shadow maps. */
layout(location = 0) in vec4 a_pos;

uniform mat4 u_lv;
uniform mat4 u_world;
out vec3 v_world;

void main()
{
    gl_Position = u_lv * vec4(a_pos.xyz, 1.0);
    v_world = (u_world * vec4(a_pos.xyz, 1.0)).xyz;
}
