// Keep in sync with quad.vert, quad.frag and quad.metal

cbuffer Viewport : register(b0) {
    float2 viewport;
};

Texture2D quad_texture : register(t0);
SamplerState quad_sampler : register(s0);

struct VertexIn {
    // The numbers match PipelineVertexAttribute::location
    float2 pos : ATTRIBUTE0;
    float2 uv : ATTRIBUTE1;
    float4 color : ATTRIBUTE2;
    float2 center : ATTRIBUTE3;
    float2 half_size : ATTRIBUTE4;
    float4 bcolor : ATTRIBUTE5;
    float4 radius : ATTRIBUTE6;
    float softness : ATTRIBUTE7;
    float4 border : ATTRIBUTE8;
    float2 dash : ATTRIBUTE9;
};

struct PixelIn {
    float4 position : SV_Position;
    float2 uv : UV;
    float4 color : COLOR;
    float2 fragpos : FRAGPOS;
    nointerpolation float2 center : CENTER;
    nointerpolation float2 half_size : HALF;
    nointerpolation float4 bcolor : BCOLOR;
    nointerpolation float4 radius : RADIUS;
    nointerpolation float softness : SOFTNESS;
    nointerpolation float4 border : BORDER;
    nointerpolation float2 dash : DASH;
};

PixelIn VertexMain(VertexIn input) {
    PixelIn output;
    // y points up here, unlike Vulkan
    output.position = float4(input.pos.x / viewport.x * 2.0 - 1.0, 1.0 - input.pos.y / viewport.y * 2.0, 0.0, 1.0);
    output.uv = input.uv;
    output.color = input.color;
    output.fragpos = input.pos;
    output.center = input.center;
    output.half_size = input.half_size;
    output.bcolor = input.bcolor;
    output.radius = input.radius;
    output.softness = input.softness;
    output.border = input.border;
    output.dash = input.dash;
    return output;
}

float Largest(float4 values) {
    return max(max(values.x, values.y), max(values.z, values.w));
}

float RoundBoxDistance(float2 p, float2 b, float4 radii) {
    float r = p.x < 0.0 ? (p.y < 0.0 ? radii.x : radii.w) : (p.y < 0.0 ? radii.y : radii.z);
    float2 q = abs(p) - b + float2(r, r);
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0, 0.0))) - r;
}

float DashCoverage(float2 p, float2 b, float4 radii, float4 border, float2 dash, float aa) {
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

float4 Shade(PixelIn input, float4 sampled) {
    if (Largest(input.radius) <= 0.0 && input.softness <= 0.0 && Largest(input.border) <= 0.0) {
        return sampled * input.color;
    }
    float2 p = input.fragpos - input.center;
    float d = RoundBoxDistance(p, input.half_size, input.radius);
    float aa = max(input.softness, 0.7) * 0.5;
    float coverage = 1.0 - smoothstep(-aa, aa, d);
    float4 color = input.color;
    if (Largest(input.border) > 0.0) {
        float4 border = input.border;
        float2 inner_center = float2(border.x - border.z, border.y - border.w) * 0.5;
        float2 inner_half = max(input.half_size - float2(border.x + border.z, border.y + border.w) * 0.5, float2(0.0, 0.0));
        float4 inner_radius = max(input.radius - float4(max(border.x, border.y), max(border.z, border.y), max(border.z, border.w), max(border.x, border.w)), float4(0.0, 0.0, 0.0, 0.0));
        float inner_d = RoundBoxDistance(p - inner_center, inner_half, inner_radius);
        float border_amount = smoothstep(-aa, aa, inner_d);
        if (input.dash.x > 0.0) {
            border_amount *= DashCoverage(p, input.half_size, input.radius, input.border, input.dash, aa);
        }
        float4 fill_premul = float4(input.color.rgb * input.color.a, input.color.a);
        float4 border_premul = float4(input.bcolor.rgb * input.bcolor.a, input.bcolor.a);
        float4 blended = lerp(fill_premul, border_premul, border_amount);
        color = blended.a > 0.0001 ? float4(blended.rgb / blended.a, blended.a) : float4(0.0, 0.0, 0.0, 0.0);
    }
    float4 result = sampled * color;
    result.a *= coverage;
    return result;
}

float4 PixelMain(PixelIn input) : SV_Target {
    return Shade(input, quad_texture.Sample(quad_sampler, input.uv));
}

// Direct3D 11 can't swizzle textures, so read red as alpha here
float4 CoveragePixelMain(PixelIn input) : SV_Target {
    return Shade(input, float4(1.0, 1.0, 1.0, quad_texture.Sample(quad_sampler, input.uv).r));
}
