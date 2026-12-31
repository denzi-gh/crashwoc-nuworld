uniform sampler2D u_source;
uniform sampler2D u_exposure;
uniform ivec4 u_rect;
uniform int u_mode; /* 0 exposed bright prefilter, 1 downsample, 2 tent upsample, 3 the glow over the frame */
uniform vec4 u_params; /* fixed exposure factor, threshold, soft knee, auto exposure enabled; mode 3: x its strength */
uniform float u_wide;  /* mode 2: how much of a level the smaller ones make */
in vec2 v_uv;
out vec4 o_col;
vec3 bright(vec3 c, float exposure)
{
    float peak = max(max(c.r,c.g),c.b) * exposure;
    float knee = max(u_params.z * u_params.y, 1e-5);
    float soft = clamp(peak-u_params.y+knee, 0.0, 2.0*knee);
    soft = soft*soft/(4.0*knee);
    return c * (max(peak-u_params.y,soft)/max(peak,1e-5));
}
void main()
{
    vec3 c = vec3(0.0);
    if (u_mode == 3) { /* one read: it covers the whole frame, and what it reads is smooth */
        o_col = vec4(texture(u_source,v_uv).rgb*u_params.x,0.0);
        return;
    }
    if (u_mode == 2) {
        /* Four bilinear reads form a 3x3 tent, blended with this level's original image. */
        vec2 d = 0.5/vec2(textureSize(u_source,0));
        c = texture(u_source,v_uv-d).rgb + texture(u_source,v_uv+d).rgb +
            texture(u_source,v_uv+vec2(d.x,-d.y)).rgb + texture(u_source,v_uv+vec2(-d.x,d.y)).rgb;
    } else {
        ivec2 p = u_rect.xy + ivec2(gl_FragCoord.xy)*2;
        float exposure = u_params.x;
        if (u_mode == 0 && u_params.w > 0.5) exposure *= exp2(texelFetch(u_exposure,ivec2(0),0).r);
        /* Extract before averaging so small bright emitters retain their energy. */
        for (int y=0;y<2;y++) for (int x=0;x<2;x++) {
            ivec2 at = clamp(p+ivec2(x,y),u_rect.xy,u_rect.xy+u_rect.zw-1);
            vec3 t = max(texelFetch(u_source,at,0).rgb,vec3(0.0));
            c += u_mode == 0 ? bright(t,exposure) : t;
        }
    }
    o_col = vec4(c*0.25,u_wide);
}
