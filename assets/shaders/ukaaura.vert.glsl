/* Uka Uka's aura (gfx/ukaaura.c): a rectangle on the screen that holds it. Each corner carries its pixel's ray in
   the mask's bind space for ukaaura.frag.glsl. */
layout(location = 0) in vec2 a_corner; /* 0 or 1 each way */

uniform vec4 u_rect; /* the rectangle in normalised device coordinates: x0, y0, x1, y1 */
uniform float u_z;   /* the depth of the aura's middle there: what the fog over it goes by */
uniform mat4 u_inv;  /* clip space to the mask's bind space */
uniform vec3 u_eye;  /* the eye in that space */

out vec3 v_ray; /* from the eye into the scene through this pixel, any length */
out vec2 v_ndc;

void main()
{
    vec2 p = mix(u_rect.xy, u_rect.zw, a_corner);
    /* A point of the pixel's ray one unit of clip w before the eye, whatever its depth: as a homogeneous point its
       difference from the eye points forward on either side of the divide. */
    vec4 q = u_inv * vec4(p, 0.0, 1.0);
    v_ray = q.xyz - u_eye * q.w;
    v_ndc = p;
    gl_Position = vec4(p, u_z, 1.0);
}
