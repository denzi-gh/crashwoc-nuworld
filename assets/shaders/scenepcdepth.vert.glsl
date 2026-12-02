/* The sun's and spots' shadow maps (src/gfx/pcshadow.c) for a PC scene's mesh (src/gfx/scenepc.c): its depth from the
   light. The vertex as scenepc.vert.glsl reads it: the position, the UV for a cut-out material. */
layout(location = 0) in vec3 a_pos;
layout(location = 3) in vec2 a_uv;

uniform mat4 u_world;
uniform mat4 u_vp;
uniform vec2 u_uvoff;
out vec2 v_uv;

void main()
{
    v_uv = a_uv + u_uvoff;
    gl_Position = u_vp * (u_world * vec4(a_pos, 1.0));
}
