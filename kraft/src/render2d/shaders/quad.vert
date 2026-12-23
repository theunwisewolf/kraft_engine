#version 450

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec2 in_center;
layout(location = 4) in vec2 in_half;
layout(location = 5) in vec4 in_bcolor;
layout(location = 6) in vec4 in_radius;
layout(location = 7) in float in_softness;
layout(location = 8) in vec4 in_border;
layout(location = 9) in vec2 in_dash;

layout(push_constant) uniform Push {
    vec2 viewport;
} pc;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;
layout(location = 2) out vec2 out_fragpos;
layout(location = 3) flat out vec2 out_center;
layout(location = 4) flat out vec2 out_half;
layout(location = 5) flat out vec4 out_bcolor;
layout(location = 6) flat out vec4 out_radius;
layout(location = 7) flat out float out_softness;
layout(location = 8) flat out vec4 out_border;
layout(location = 9) flat out vec2 out_dash;

void main() {
    vec2 ndc = vec2(in_pos.x / pc.viewport.x * 2.0 - 1.0,
                    in_pos.y / pc.viewport.y * 2.0 - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    out_uv = in_uv;
    out_color = in_color;
    out_fragpos = in_pos;
    out_center = in_center;
    out_half = in_half;
    out_bcolor = in_bcolor;
    out_radius = in_radius;
    out_softness = in_softness;
    out_border = in_border;
    out_dash = in_dash;
}
