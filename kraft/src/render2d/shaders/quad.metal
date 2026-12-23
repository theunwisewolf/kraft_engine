#include <metal_stdlib>
using namespace metal;

// Keep in sync with quad.vert, quad.frag and quad.hlsl

struct QuadVertex {
    float2 pos [[attribute(0)]];
    float2 uv [[attribute(1)]];
    float4 color [[attribute(2)]];
    float2 center [[attribute(3)]];
    float2 half_size [[attribute(4)]];
    float4 bcolor [[attribute(5)]];
    float4 radius [[attribute(6)]];
    float softness [[attribute(7)]];
    float4 border [[attribute(8)]];
    float2 dash [[attribute(9)]];
};

struct QuadFragment {
    float4 position [[position]];
    float2 uv;
    float4 color;
    float2 fragpos;
    float2 center [[flat]];
    float2 half_size [[flat]];
    float4 bcolor [[flat]];
    float4 radius [[flat]]; // top-left, top-right, bottom-right, bottom-left
    float softness [[flat]];
    float4 border [[flat]]; // left, top, right, bottom
    float2 dash [[flat]];   // a dash's length and the gap after it, or zero for a solid border
};

// y points up here, unlike Vulkan
vertex QuadFragment quad_vertex(QuadVertex in [[stage_in]], constant float2& viewport [[buffer(1)]]) {
    QuadFragment out;
    out.position = float4(in.pos.x / viewport.x * 2.0 - 1.0, 1.0 - in.pos.y / viewport.y * 2.0, 0.0, 1.0);
    out.uv = in.uv;
    out.color = in.color;
    out.fragpos = in.pos;
    out.center = in.center;
    out.half_size = in.half_size;
    out.bcolor = in.bcolor;
    out.radius = in.radius;
    out.softness = in.softness;
    out.border = in.border;
    out.dash = in.dash;
    return out;
}

float largest(float4 values) {
    return max(max(values.x, values.y), max(values.z, values.w));
}

// y points down, so p's quadrant picks the corner
float sd_round_box(float2 p, float2 b, float4 radii) {
    float r = p.x < 0.0 ? (p.y < 0.0 ? radii.x : radii.w) : (p.y < 0.0 ? radii.y : radii.z);
    float2 q = abs(p) - b + float2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0))) - r;
}

// Dash coverage at p, which is on the border
// Each side runs from the middle of one corner to the middle of the next, with a whole number of dashes and one centered on each corner
// The nearest side is turned to the top, so only one case has to be handled
float dash_coverage(float2 p, float2 b, float4 radii, float4 border, float2 dash, float aa) {
    float to_top = b.y + p.y;
    float to_right = b.x - p.x;
    float to_bottom = b.y - p.y;
    float to_left = b.x + p.x;
    float nearest = min(min(to_top, to_right), min(to_bottom, to_left));
    float2 q = p;
    float2 side = b;
    float start_radius = radii.x;
    float end_radius = radii.y;
    float width = border.y;
    if (nearest == to_right) {
        q = float2(p.y, -p.x);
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
        q = float2(-p.y, p.x);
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
        float2 v = q - float2(-side.x + start_radius, -side.y + start_radius);
        along = start_middle * (atan2(v.y, v.x) + 2.3561945);
    } else if (q.x > side.x - end_radius) {
        float2 v = q - float2(side.x - end_radius, -side.y + end_radius);
        along = start_arc + straight + end_middle * (atan2(v.y, v.x) + 1.5707963);
    }
    float total = start_arc + straight + end_middle * 0.7853982;
    float period = total / max(round(total / (dash.x + dash.y)), 1.0);
    float drawn = period * dash.x / (dash.x + dash.y);
    float from_centre = abs(along - round(along / period) * period);
    return 1.0 - smoothstep(drawn * 0.5 - aa, drawn * 0.5 + aa, from_centre);
}

fragment float4 quad_fragment(QuadFragment in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler tex_sampler [[sampler(0)]]) {
    float4 t = tex.sample(tex_sampler, in.uv);
    if (largest(in.radius) <= 0.0 && in.softness <= 0.0 && largest(in.border) <= 0.0) {
        return t * in.color;
    }
    float2 p = in.fragpos - in.center;
    float d = sd_round_box(p, in.half_size, in.radius);
    // The full width of the fade, not the reach on each side; at twice this, a 1 pixel border never reaches its own color
    float aa = max(in.softness, 0.7) * 0.5;
    float cov = 1.0 - smoothstep(-aa, aa, d);
    float4 col = in.color;
    if (largest(in.border) > 0.0) {
        // The inner corners shrink by the border's width, the same way CSS does it
        float2 inner_center = float2(in.border.x - in.border.z, in.border.y - in.border.w) * 0.5;
        float2 inner_half = max(in.half_size - float2(in.border.x + in.border.z, in.border.y + in.border.w) * 0.5, float2(0.0));
        float4 inner_radius = max(in.radius - float4(max(in.border.x, in.border.y), max(in.border.z, in.border.y), max(in.border.z, in.border.w), max(in.border.x, in.border.w)), float4(0.0));
        float inner_d = sd_round_box(p - inner_center, inner_half, inner_radius);
        float bf = smoothstep(-aa, aa, inner_d);
        if (in.dash.x > 0.0) {
            bf *= dash_coverage(p, in.half_size, in.radius, in.border, in.dash, aa);
        }
        // Premultiplied, or a transparent fill next to an opaque border gets a bright seam
        float4 fill_premul = float4(in.color.rgb * in.color.a, in.color.a);
        float4 border_premul = float4(in.bcolor.rgb * in.bcolor.a, in.bcolor.a);
        float4 blended = mix(fill_premul, border_premul, bf);
        col = blended.a > 0.0001 ? float4(blended.rgb / blended.a, blended.a) : float4(0.0);
    }
    float4 out_color = t * col;
    out_color.a *= cov;
    return out_color;
}
