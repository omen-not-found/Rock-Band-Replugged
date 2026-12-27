#version 450
// See imgui.vert. ImGui binds its texture (set 0) and sampler (set 1)
// separately; the Vulkan layer over deko3d pairs them for this one slot.
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec4 in_color;
layout(location = 1) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = in_color * texture(atlas, in_uv);
}
