#version 450

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_fragpos;
layout(location = 3) flat in vec2 in_center;
layout(location = 4) flat in vec2 in_half;
layout(location = 5) flat in vec4 in_bcolor;
layout(location = 6) flat in vec4 in_radius; // top-left, top-right, bottom-right, bottom-left
layout(location = 7) flat in float in_softness;
layout(location = 8) flat in vec4 in_border; // left, top, right, bottom
layout(location = 9) flat in vec2 in_dash; // a dash's length and the gap after it, or zero for a solid border

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) out vec4 out_color;

float largest(vec4 values) {
    return max(max(values.x, values.y), max(values.z, values.w));
}

// y points down, so p's quadrant picks the corner
float sd_round_box(vec2 p, vec2 b, vec4 radii) {
    float r = p.x < 0.0 ? (p.y < 0.0 ? radii.x : radii.w) : (p.y < 0.0 ? radii.y : radii.z);
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}

// Dash coverage at p, which is on the border
// Each side runs from the middle of one corner to the middle of the next, with a whole number of dashes and one centered on each corner
// The nearest side is turned to the top, so only one case has to be handled
float dash_coverage(vec2 p, vec2 b, vec4 radii, vec4 border, vec2 dash, float aa) {
    float to_top = b.y + p.y;
    float to_right = b.x - p.x;
    float to_bottom = b.y - p.y;
    float to_left = b.x + p.x;
    float nearest = min(min(to_top, to_right), min(to_bottom, to_left));
    vec2 q = p;
    vec2 side = b;
    float start_radius = radii.x;
    float end_radius = radii.y;
    float width = border.y;
    if (nearest == to_right) {
        q = vec2(p.y, -p.x);
        side = b.yx;
        start_radius = radii.y;
        end_radius = radii.z;
        width = border.z;
    } else if (nearest == to_bottom) {
        q = -p;
        start_radius = radii.z;
        end_radius = radii.w;
        width = border.w;
    } else if (nearest == to_left) {
        q = vec2(-p.y, p.x);
        side = b.yx;
        start_radius = radii.w;
        end_radius = radii.x;
        width = border.x;
    }
    float start_middle = max(start_radius - width * 0.5, 0.0);
    float end_middle = max(end_radius - width * 0.5, 0.0);
    float start_arc = start_middle * 0.7853982;
    float straight = max(side.x * 2.0 - start_radius - end_radius, 0.0);
    float along = start_arc + q.x + side.x - start_radius;
    if (q.x < -side.x + start_radius) {
        vec2 v = q - vec2(-side.x + start_radius, -side.y + start_radius);
        along = start_middle * (atan(v.y, v.x) + 2.3561945);
    } else if (q.x > side.x - end_radius) {
        vec2 v = q - vec2(side.x - end_radius, -side.y + end_radius);
        along = start_arc + straight + end_middle * (atan(v.y, v.x) + 1.5707963);
    }
    float total = start_arc + straight + end_middle * 0.7853982;
    float period = total / max(round(total / (dash.x + dash.y)), 1.0);
    float drawn = period * dash.x / (dash.x + dash.y);
    float from_centre = abs(along - round(along / period) * period);
    return 1.0 - smoothstep(drawn * 0.5 - aa, drawn * 0.5 + aa, from_centre);
}

void main() {
    vec4 t = texture(tex, in_uv);
    if (largest(in_radius) <= 0.0 && in_softness <= 0.0 && largest(in_border) <= 0.0) {
        out_color = t * in_color;
        return;
    }
    vec2 p = in_fragpos - in_center;
    float d = sd_round_box(p, in_half, in_radius);
    // The full width of the fade, not the reach on each side; at twice this, a 1 pixel border never reaches its own color
    float aa = max(in_softness, 0.7) * 0.5;
    float cov = 1.0 - smoothstep(-aa, aa, d);
    vec4 col = in_color;
    if (largest(in_border) > 0.0) {
        // The inner corners shrink by the border's width, the same way CSS does it
        vec2 inner_center = vec2(in_border.x - in_border.z, in_border.y - in_border.w) * 0.5;
        vec2 inner_half = max(in_half - vec2(in_border.x + in_border.z, in_border.y + in_border.w) * 0.5, vec2(0.0));
        vec4 inner_radius = max(in_radius - vec4(max(in_border.x, in_border.y), max(in_border.z, in_border.y), max(in_border.z, in_border.w), max(in_border.x, in_border.w)), vec4(0.0));
        float inner_d = sd_round_box(p - inner_center, inner_half, inner_radius);
        float bf = smoothstep(-aa, aa, inner_d);
        if (in_dash.x > 0.0) {
            bf *= dash_coverage(p, in_half, in_radius, in_border, in_dash, aa);
        }
        // Premultiplied, or a transparent fill next to an opaque border gets a bright seam
        vec4 fill_premul = vec4(in_color.rgb * in_color.a, in_color.a);
        vec4 border_premul = vec4(in_bcolor.rgb * in_bcolor.a, in_bcolor.a);
        vec4 blended = mix(fill_premul, border_premul, bf);
        col = blended.a > 0.0001 ? vec4(blended.rgb / blended.a, blended.a) : vec4(0.0);
    }
    out_color = t * col;
    out_color.a *= cov;
}
