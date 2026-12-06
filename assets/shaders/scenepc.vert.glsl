/* The PC scene's meshes (src/gfx/scenepc.c, docs/gsp-spec.md MATL): a GSP vertex as the file declares it, the
   material's shading in float. Colours in the game's units: 1 = 0x80 (the file's colours are already k / 128). */
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_nrm;  /* f32 x 3, or an octahedral snorm16 x 2 (u_attribs.y) */
layout(location = 2) in vec4 a_size; /* a sprite's width and height (xy); a mesh's tangent (xyz, w the bitangent's
                                        sign), lit with a normal map */
layout(location = 3) in vec2 a_uv;
layout(location = 5) in vec4 a_col;
layout(location = 6) in uvec4 a_wave; /* x: the water vertex's wave (GSP 1.1) */

uniform mat4 u_lv;      /* local x view, as the backend makes it for every draw */
uniform int u_kind;     /* 0 baked, 1 lambert, 2 lambert_add, 3 lambert_alpha, 4 env, 5 unlit, 6 water, 7 water with
                           its UVs, 8 glass, 9 lit (per pixel, in the fragment shader) */
uniform mat4 u_world;   /* lit: object to world */
uniform int u_litmode;  /* lit: 0 albedo vertex colour x diffuse; as pclit.c's objects: 1 TRIC (the vertex colour
                           added, the diffuse lit), 2 TRICDV (the vertex colour lit) */
uniform vec4 u_diffuse; /* x128 */
uniform vec2 u_uvoff;
uniform vec4 u_ambient; /* the draw's lights in the object's space */
uniform vec4 u_dir[3];
uniform vec4 u_col[3];
uniform vec4 u_uv[4];   /* an environment pass: the UV matrix, its offset in row 3 */
uniform ivec4 u_attribs; /* x the mesh has colours, y its normals are octahedral, z it has normals, w waves */
uniform int u_spritemode; /* 0 a mesh; a sprite set (a_uv its corner, 0 or 1): 1 face-on, 2 face-Y */
uniform vec4 u_sprite;    /* face-on: the size to clip space (xy); face-Y: the camera's right in local space */
uniform vec4 u_waves[32]; /* water: per wave the texture offset (xy) and the lift in y (w), as the game makes them */
uniform vec4 u_water;     /* x: the material's scale of the waves' offset (glass: of the normals') */

out vec2 v_uv;
out vec4 v_colour;
out float v_w;
out vec3 v_local; /* the point in the object's space (the enhanced water's view of it) */
out vec3 v_world; /* lit: the point and its normal in the world */
out vec3 v_wnrm;
out vec3 v_emit;  /* lit: what the light adds to */
out vec4 v_wtan;  /* lit: the tangent in the world, w the bitangent's sign (where the mesh has tangents) */

vec3 octahedral(vec2 e)
{
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) {
        n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

void main()
{
    v_local = a_pos;
    v_world = vec3(0.0);
    v_wnrm = vec3(0.0, 1.0, 0.0);
    v_emit = vec3(0.0);
    v_wtan = vec4(1.0, 0.0, 0.0, 1.0);
    if (u_spritemode != 0) {
        vec2 corner = 1.0 - 2.0 * a_uv;
        if (u_spritemode == 1) {
            gl_Position = u_lv * vec4(a_pos, 1.0);
            gl_Position.xy += corner * a_size.xy * u_sprite.xy;
        } else {
            vec3 p = a_pos - corner.x * a_size.x * u_sprite.xyz + vec3(0.0, corner.y * a_size.y, 0.0);
            gl_Position = u_lv * vec4(p, 1.0);
        }
        v_w = gl_Position.w;
        v_uv = a_uv;
        v_colour = a_col;
        return;
    }
    if (u_kind == 6 || u_kind == 7) {
        /* Water (6, 7 with its own UV): the vertex lifted by its wave, the wave's offset on the texture. */
        vec4 wave = u_waves[u_attribs.w != 0 ? int(a_wave.x & 31u) : 0];
        v_local = vec3(a_pos.x, a_pos.y + wave.w, a_pos.z);
        gl_Position = u_lv * vec4(v_local, 1.0);
        v_w = gl_Position.w;
        v_world = (u_world * vec4(v_local, 1.0)).xyz;
        v_uv = wave.xy * u_water.x;
        if (u_kind == 7) {
            v_uv += a_uv + u_uvoff;
            v_colour = u_attribs.x != 0 ? a_col : vec4(1.0);
        } else {
            v_colour = u_diffuse / 128.0;
        }
        return;
    }
    vec3 n = u_attribs.z == 0 ? vec3(0.0, 1.0, 0.0) : u_attribs.y != 0 ? octahedral(a_nrm.xy) : a_nrm;
    vec4 colour = u_attribs.x != 0 ? a_col : vec4(1.0);
    gl_Position = u_lv * vec4(a_pos, 1.0);
    v_w = gl_Position.w;
    v_uv = a_uv + u_uvoff;
    vec4 lit = u_ambient;
    vec4 lights = vec4(0.0);
    for (int i = 0; i < 3; i++) {
        lights += u_col[i] * max(dot(u_dir[i].xyz, n), 0.0);
    }
    lit.rgb += lights.rgb;
    vec4 diffuse = u_diffuse / 128.0;
    float top = 255.0 / 128.0;
    if (u_kind == 1) {
        v_colour = vec4(min(lit.rgb * colour.rgb, vec3(top)), colour.a);
    } else if (u_kind == 2) {
        v_colour = vec4(min(colour.rgb + diffuse.rgb * lit.rgb, vec3(top)), colour.a);
    } else if (u_kind == 3) {
        v_colour = vec4(colour.rgb, colour.a * min(lights.a, 1.0));
    } else if (u_kind == 4) {
        v_colour = diffuse;
        v_uv = vec2(dot(u_uv[0].xyz, n), dot(u_uv[1].xyz, n)) + u_uv[3].xy;
    } else if (u_kind == 5) {
        v_colour = diffuse;
    } else if (u_kind == 9) {
        /* Lit: the albedo here (vertex colour x diffuse), the light per pixel. */
        v_colour = vec4(u_litmode == 1 ? diffuse.rgb : u_litmode == 2 ? colour.rgb : colour.rgb * diffuse.rgb,
                        colour.a);
        v_emit = u_litmode == 1 ? colour.rgb : vec3(0.0);
        v_world = (u_world * vec4(a_pos, 1.0)).xyz;
        mat3 basis = mat3(u_world);
        v_wnrm = transpose(inverse(basis)) * n;
        v_wtan = vec4(basis * a_size.xyz, (a_size.w < 0.0 ? -1.0 : 1.0) * (determinant(basis) < 0.0 ? -1.0 : 1.0));
    } else if (u_kind == 8) {
        /* Glass: the frame behind it moved by the normal, as the environment map's UVs scaled down. */
        v_colour = diffuse;
        v_uv = (vec2(dot(u_uv[0].xyz, n), dot(u_uv[1].xyz, n)) + u_uv[3].xy) * u_water.x;
    } else {
        v_colour = colour;
    }
}
