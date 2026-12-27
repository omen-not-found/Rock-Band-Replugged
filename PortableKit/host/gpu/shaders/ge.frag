#version 450

layout(location = 0) in vec2 frag_texcoord;
layout(location = 1) in vec4 frag_color;
layout(location = 2) in vec3 frag_specular;
layout(location = 3) in float frag_fog;
layout(location = 4) flat in vec4 frag_uv_rect;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D guest_texture;

// False for pipelines of draws without an alpha test (texture_params.w 0):
// the discard below is then compiled out, so tiled GPUs keep their early
// depth test and hidden surface removal for them.
layout(constant_id = 0) const bool kAlphaTest = true;

// The draw's switches, for pipelines made for one combination of them: every
// branch on them below is then compiled out, which on a small GPU is most of
// the shader. Bits 0..4: texture_params.x's flags, 5..6: texture function,
// 7: fog, 8: lit (a specular colour), 9: alpha test 7 (else 6), 10: flag 32. Below 0 they
// are read from the push constants. Set by fragment_variant() in
// vulkan_renderer.cpp; tools/embed_deko3d_shaders.py lists the ones the
// Switch build has.
layout(constant_id = 1) const int kVariant = -1;

layout(push_constant) uniform Push {
    mat4 transform;
    vec4 viewport;
    vec4 texture_params; // x: texture enabled (+2 clamp u, +4 clamp v, +8 quad rect, +16 clamp per mip level, +32 clamped axes per vertex), y: texture function, z: alpha ref, w: alpha func
    vec4 uv_transform;
    vec4 view_z;
} push;

// Only the fog colour is read here; the block is described in ge.vert.
layout(set = 1, binding = 0) uniform Environment {
    vec4 ambient;
    vec4 fog;
    vec4 fog_color;
} lighting;

void main() {
    vec4 color = frag_color;
    int flags = kVariant < 0 ? int(push.texture_params.x + 0.5) : ((kVariant & 31) | ((kVariant >> 5) & 32));
    if (flags != 0) {
        vec4 rect = frag_uv_rect;
        float read_level = textureQueryLod(guest_texture, frag_texcoord).x;
        // A transformed quad's range (bit 8) is its corners' coordinates:
        // keep samples inside it by half a texel of the smaller mip level
        // read here, so filtering does not reach the atlas texels beyond it
        // (a high-resolution replacement has them right up to its edge). The
        // third level's texels and on may average some of those in: a whole
        // one there. No more than needed: what is kept out repeats the row
        // before it, and the faint tip of an O became a bump on its side.
        if ((flags & 8) != 0) {
            float level = max(ceil(read_level), 0.0);
            vec2 half_texel = (level > 2.0 ? 1.0 : 0.5) * exp2(level) / vec2(textureSize(guest_texture, 0));
            vec2 centre = (rect.xy + rect.zw) * 0.5;
            rect = vec4(min(rect.xy + half_texel, centre), max(rect.zw - half_texel, centre));
        }
        vec2 uv = clamp(frag_texcoord, rect.xy, rect.zw);
        // The GE's clamp wrap mode, per axis (texture_params.x bits 1 and 2):
        // the sampler repeats, so the coordinate stays between the centres of
        // the edge texels, which is what clamping to the edge samples. With
        // bit 16 those are the edge texels of the smaller mip level read here:
        // a mip-mapped replacement drawn smaller than its size reads a level
        // whose edge texels are wider, and filtering there wrapped the far
        // edge in as a thin line where mirrored or tiled pieces meet.
        if ((flags & 6) != 0) {
            vec2 half_texel = 0.5 / vec2(textureSize(guest_texture, 0));
            if ((flags & 16) != 0) {
                float level = clamp(ceil(read_level), 0.0,
                                    float(textureQueryLevels(guest_texture) - 1));
                half_texel *= exp2(level);
            }
            if ((flags & 32) != 0) {
                // Each vertex says which axes are clamped: its range is the
                // whole texture along those and without end along the others.
                uv = clamp(uv, rect.xy + half_texel, rect.zw - half_texel);
            } else {
            if ((flags & 2) != 0) uv.x = clamp(uv.x, half_texel.x, 1.0 - half_texel.x);
            if ((flags & 4) != 0) uv.y = clamp(uv.y, half_texel.y, 1.0 - half_texel.y);
            }
        }
        // Read where the coordinate really is, which gives the right mip
        // level, and again only where it is held at an edge. Held, it does not
        // change from pixel to pixel, so a plain read there takes the
        // full-size level: single bright pixels where a round shape touches
        // the edge.
        vec4 texel = texture(guest_texture, frag_texcoord);
        if (uv != frag_texcoord) texel = textureLod(guest_texture, uv, read_level);
        int function = kVariant < 0 ? int(push.texture_params.y + 0.5) : ((kVariant >> 5) & 3);
        if (function == 0) {          // modulate
            color *= texel;
        } else if (function == 1) {   // decal
            color = vec4(mix(color.rgb, texel.rgb, texel.a), color.a);
        } else if (function == 2) {   // blend
            color = vec4(mix(color.rgb, texel.rgb, texel.rgb), color.a * texel.a);
        } else {                      // replace and everything else
            color = texel;
        }
    }

    // A separate specular term is added after texturing, then fog blends
    // towards its colour; neither touches alpha.
    if (kVariant < 0 || (kVariant & 256) != 0) color.rgb = min(color.rgb + frag_specular, vec3(1.0));
    bool fogged = kVariant < 0 ? (int(push.viewport.w + 0.5) & 1) != 0 : (kVariant & 128) != 0;
    if (fogged) color.rgb = mix(lighting.fog_color.rgb, color.rgb, clamp(frag_fog, 0.0, 1.0));

    // PSP alpha test, evaluated per fragment.
    if (!kAlphaTest) {
        out_color = color;
        return;
    }
    int alpha_function = kVariant < 0 ? int(push.texture_params.w + 0.5) : ((kVariant & 512) != 0 ? 7 : 6);
    float reference = push.texture_params.z / 255.0;
    float alpha = color.a;
    bool passed = true;
    if (alpha_function == 1) passed = false;                     // never
    else if (alpha_function == 2) passed = abs(alpha - reference) < 0.002;
    else if (alpha_function == 3) passed = abs(alpha - reference) >= 0.002;
    else if (alpha_function == 4) passed = alpha < reference;
    else if (alpha_function == 5) passed = alpha <= reference;
    else if (alpha_function == 6) passed = alpha > reference;
    else if (alpha_function == 7) passed = alpha >= reference;
    if (!passed) discard;

    out_color = color;
}
