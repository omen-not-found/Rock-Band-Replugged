#!/usr/bin/env python3
"""Rewrites the renderer's Vulkan GLSL for uam, the deko3d shader compiler.

The Switch build runs the Vulkan renderer on a small Vulkan layer over
deko3d (host/platform/switch/vulkan_deko3d.cpp). Its shaders are the same
files, with what only Vulkan GLSL has turned into what uam accepts:

  layout(push_constant) uniform  ->  a uniform block at binding 15, which the
                                     layer fills with dkCmdBufPushConstants
  layout(set = S, binding = B)   ->  layout(binding = S * 4 + B); the layer
                                     binds descriptor sets the same way
  layout(constant_id = N) const  ->  a #define SPEC_N, one binary per value
  gl_VertexIndex                 ->  gl_VertexID
  gl_InstanceIndex               ->  the draw's first instance, from a uniform
                                     block at binding 14 that the layer fills,
                                     plus gl_InstanceID

Usage: deko3d_glsl.py IN OUT [NAME=VALUE ...]  (defines; SPEC_N=value too)
"""
import re
import sys

PUSH_BINDING = 15
DRAW_BINDING = 14
SET_STRIDE = 4


def convert(text, defines):
    text = re.sub(r"#version\s+\d+", "#version 460", text, count=1)
    header = "".join(f"#define {k} {v}\n" for k, v in defines.items())
    text = re.sub(r"(#version 460[^\n]*\n)", lambda m: m.group(1) + header, text, count=1)
    text = re.sub(r"layout\s*\(\s*push_constant\s*\)\s*uniform",
                  f"layout(std140, binding = {PUSH_BINDING}) uniform", text)

    def set_binding(m):
        before, s, b, after = m.group(1), int(m.group(2)), int(m.group(3)), m.group(4)
        return f"layout({before}binding = {s * SET_STRIDE + b}{after})"
    text = re.sub(r"layout\s*\(([^)]*?)set\s*=\s*(\d+)\s*,\s*binding\s*=\s*(\d+)([^)]*)\)", set_binding, text)

    def spec(m):
        n, kind, name, default = m.group(1), m.group(2), m.group(3), m.group(4)
        return (f"#ifndef SPEC_{n}\n#define SPEC_{n} {default}\n#endif\n"
                f"const {kind} {name} = {kind}(SPEC_{n});")
    text = re.sub(r"layout\s*\(\s*constant_id\s*=\s*(\d+)\s*\)\s*const\s+(\w+)\s+(\w+)\s*=\s*([^;]+);", spec, text)
    text = text.replace("gl_VertexIndex", "gl_VertexID")
    if "gl_InstanceIndex" in text:
        text = text.replace("gl_InstanceIndex", "(int(dk_draw.first_instance) + gl_InstanceID)")
        block = f"layout(std140, binding = {DRAW_BINDING}) uniform DkDraw {{ uint first_instance; }} dk_draw;\n"
        text = text.replace("#version 460\n" + header, "#version 460\n" + header + block, 1)
    return text


def main():
    src, dst = sys.argv[1], sys.argv[2]
    defines = {}
    for arg in sys.argv[3:]:
        k, _, v = arg.partition("=")
        defines[k] = v if v else "1"
    with open(src, encoding="utf-8") as f:
        text = f.read()
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write(convert(text, defines))


if __name__ == "__main__":
    main()
