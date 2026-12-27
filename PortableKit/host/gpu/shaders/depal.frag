#version 450

// A render target read through a palette: a CLUT16 or CLUT32 texture laid
// over a framebuffer with pixels of the same size, which games use for colour
// effects (one channel at a time through a table). Each pixel's value as the
// GE would have stored it is rebuilt from the target's colour and looked up in
// the palette, at the target's own resolution, so the effect stays as sharp as
// the scene it reads.

layout(set = 0, binding = 0) uniform sampler2D source;
layout(set = 1, binding = 0) uniform sampler2D palette;

layout(push_constant) uniform Depal {
    // The CLUT's shift, mask and offset (in units of 16 entries), and the
    // target's pixel format (0:5650 1:5551 2:4444 3:8888).
    uvec4 params;
} depal;

layout(location = 0) in vec2 picture;
layout(location = 0) out vec4 color;

uint channel(float value, float levels) { return uint(round(clamp(value, 0.0, 1.0) * levels)); }

void main() {
    const vec4 c = texelFetch(source, ivec2(gl_FragCoord.xy), 0);
    uint value;
    switch (depal.params.w) {
    case 0u:
        value = channel(c.r, 31.0) | channel(c.g, 63.0) << 5u | channel(c.b, 31.0) << 11u;
        break;
    case 1u:
        value = channel(c.r, 31.0) | channel(c.g, 31.0) << 5u | channel(c.b, 31.0) << 10u | channel(c.a, 1.0) << 15u;
        break;
    case 2u:
        value = channel(c.r, 15.0) | channel(c.g, 15.0) << 4u | channel(c.b, 15.0) << 8u | channel(c.a, 15.0) << 12u;
        break;
    default:
        value = channel(c.r, 255.0) | channel(c.g, 255.0) << 8u | channel(c.b, 255.0) << 16u | channel(c.a, 255.0) << 24u;
        break;
    }
    const uint entry = ((value >> depal.params.x) & depal.params.y) | (depal.params.z << 4u);
    color = texelFetch(palette, ivec2(int(entry & 511u), 0), 0);
}
