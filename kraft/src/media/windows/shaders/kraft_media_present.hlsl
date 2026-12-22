// The shaders VideoPresenter draws a decoded picture into a window with
// The picture comes as two planes, luma and a half-size plane of chroma pairs, in video range
// An HDR picture (PQ BT.2020) goes to an HDR swap chain as it is, and to an SDR one through a tone map; an SDR picture
// (BT.709) goes as it is

Texture2D<float> luma_texture : register(t0);
Texture2D<float2> chroma_texture : register(t1);
SamplerState linear_sampler : register(s0);

cbuffer PresentConstants : register(b0) {
    // Turns a sample into the stream's code value: 255 for 8 bits, 65535 / 64 for 10 bits kept at the top of 16
    float code_scale;

    // The video range in code values: luma starts at `luma_offset` and spans `luma_range`; chroma is centred on
    // `chroma_offset` and spans `chroma_range`
    float luma_offset;
    float luma_range;
    float chroma_offset;

    float chroma_range;

    // Above 0.5: the picture's matrix is BT.2020, otherwise BT.709
    float matrix_is_bt2020;

    // Above 0.5: the picture is PQ BT.2020 and the window wants sRGB
    float tone_map;

    // The brightness in the picture taken as SDR white
    float white_nits;

    // The brightest the picture is taken to be; the tone map lands it on white
    float peak_nits;
    float3 unused;
};

struct PresentVertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

// One triangle that covers the viewport, from the vertex index alone, with `uv` running from 0 to 1 across it
PresentVertex PresentVertexMain(uint vertex_id : SV_VertexID) {
    float2 corner = float2((vertex_id << 1) & 2, vertex_id & 2);
    PresentVertex output;
    output.position = float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = corner;
    return output;
}

// The PQ curve undone: a signal from 0 to 1 to brightness in nits, up to 10000
float3 NitsFromPq(float3 pq) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 powered = pow(saturate(pq), 1.0 / m2);
    return pow(max(powered - c1, 0.0) / (c2 - c3 * powered), 1.0 / m1) * 10000.0;
}

float3 SrgbFromLinear(float3 linear_color) {
    float3 low = linear_color * 12.92;
    float3 high = 1.055 * pow(linear_color, 1.0 / 2.4) - 0.055;
    return lerp(low, high, step(0.0031308, linear_color));
}

// Leaves everything up to three quarters of white as it is and bends what is above it, so `peak` lands on white
// The bend starts at the same slope, so the curve has no corner there
float ToneMapLuminance(float luminance, float peak) {
    const float knee = 0.75;
    if (luminance <= knee) {
        return luminance;
    }
    float along = saturate((luminance - knee) / (peak - knee));
    float steepness = (peak - knee) / (1.0 - knee);
    return knee + (1.0 - knee) * (1.0 - pow(1.0 - along, steepness));
}

// Turns the picture's two planes into RGB, as it comes or tone-mapped to sRGB when `tone_map` is on
float4 PresentPixelMain(PresentVertex input) : SV_Target {
    // Code values to Y from 0 to 1, and Cb and Cr from -0.5 to 0.5
    float luma_code = luma_texture.Sample(linear_sampler, input.uv) * code_scale;
    float2 chroma_code = chroma_texture.Sample(linear_sampler, input.uv) * code_scale;
    float y = (luma_code - luma_offset) / luma_range;
    float2 c = (chroma_code - chroma_offset) / chroma_range;

    float3 rgb;
    if (matrix_is_bt2020 > 0.5) {
        rgb = float3(y + 1.4746 * c.y, y - 0.16455 * c.x - 0.57135 * c.y, y + 1.8814 * c.x);
    } else {
        rgb = float3(y + 1.5748 * c.y, y - 0.18732 * c.x - 0.46812 * c.y, y + 1.8556 * c.x);
    }
    rgb = saturate(rgb);

    // PQ BT.2020 to linear BT.709 in units of `white_nits`, then tone-mapped by luminance, so colours keep their hue,
    // then sRGB
    if (tone_map > 0.5) {
        float3 nits = NitsFromPq(rgb);
        float3 bt709 = float3(dot(nits, float3(1.660491, -0.587641, -0.072850)), dot(nits, float3(-0.124550, 1.132900, -0.008349)),
                              dot(nits, float3(-0.018151, -0.100579, 1.118730)));
        bt709 = max(bt709, 0.0) / white_nits;
        float luminance = dot(bt709, float3(0.2126, 0.7152, 0.0722));
        if (luminance > 0.0) {
            bt709 *= ToneMapLuminance(luminance, peak_nits / white_nits) / luminance;
        }
        rgb = SrgbFromLinear(saturate(bt709));
    }
    return float4(rgb, 1.0);
}
