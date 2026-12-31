/* The title's meteor (gfx/meteor.c): its trail, a strip along the way it came, facing the eye. Row 0 is just ahead of
   the rock, the last where it was u_shape.y seconds ago; it widens as it goes. */
uniform mat4 u_lv;
uniform vec4 u_at;    /* the rock's middle, radius */
uniform vec4 u_dir;   /* its heading, speed */
uniform vec4 u_eye;
uniform vec4 u_shape; /* the last row, the trail's life, seconds since it set out */
out vec3 v_way;       /* across (radii), behind the rock (radii), along the way itself (radii) */
out vec2 v_trail;     /* across (-1 to 1), age (0 to 1) */
void main() {
    float row = float(gl_VertexID >> 1) / u_shape.x, across = float(gl_VertexID & 1) * 2.0 - 1.0;
    float t = row * row, size = u_at.w; /* closer rows near the rock, where the trail changes most */
    float behind = t * (u_dir.w * u_shape.y + 2.6 * size) - 2.6 * size;
    float age = max(behind, 0.0) / (u_dir.w * u_shape.y);
    vec3 p = u_at.xyz - u_dir.xyz * behind, side = normalize(cross(u_dir.xyz, p - u_eye.xyz));
    float wide = size * (2.6 + 2.1 * sqrt(age));
    v_way = vec3(across * wide, behind, u_dir.w * u_shape.z - behind) / size;
    v_trail = vec2(across, age);
    gl_Position = u_lv * vec4(p + side * across * wide, 1.0);
}
