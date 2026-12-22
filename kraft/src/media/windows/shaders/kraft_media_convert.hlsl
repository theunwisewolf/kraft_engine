// The shaders VideoConvert and VideoTestMotion draw with
// A captured HDR desktop comes in as scRGB (linear, BT.709 primaries, 1.0 = 80 nits) and leaves as BT.2020 primaries
// with the PQ curve (SMPTE ST 2084), full-range RGB for a 10-bit target; SDR is only ever scaled

Texture2D<float4> source_texture : register(t0);

struct VertexOutput {
    float4 position : SV_Position;
};

// One triangle that covers the target, from the vertex index alone
VertexOutput VertexMain(uint vertex_id : SV_VertexID) {
    float2 corner = float2((vertex_id << 1) & 2, vertex_id & 2);
    VertexOutput output;
    output.position = float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

cbuffer MotionConstants : register(b0) {
    float motion_frame;
    float3 motion_unused;
};

// A moving test picture in scRGB; a frame number gives the same picture on every machine
// Drifting colour bands, a block of noise no encoder can predict, and a square at 1000 nits that travels across
float4 MotionPixelMain(VertexOutput input) : SV_Target {
    float2 position = floor(input.position.xy);
    float phase = (position.x + position.y * 0.5 + motion_frame * 6.0) * 0.015;
    float3 color = 1.0 + sin(phase + float3(0.0, 2.1, 4.2));

    if (position.x < 400.0 && position.y < 400.0) {
        uint hashed = (uint)position.x * 374761393u + (uint)position.y * 668265263u + (uint)motion_frame * 2246822519u;
        hashed = (hashed ^ (hashed >> 13)) * 1274126177u;
        hashed = hashed ^ (hashed >> 16);
        color = (hashed & 0xFFFFu) / 65535.0 * 1.5;
    }

    float square_left = fmod(motion_frame * 7.0, 900.0) + 450.0;
    if (position.x >= square_left && position.x < square_left + 160.0 && position.y >= 120.0 && position.y < 280.0) {
        color = 12.5;
    }
    return float4(color, 1.0);
}

static const float SCRGB_WHITE_NITS = 80.0;
static const float PQ_PEAK_NITS = 10000.0;

// The PQ curve: brightness in nits, up to 10000, to a signal from 0 to 1
float3 PqFromNits(float3 nits) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 powered = pow(saturate(nits / PQ_PEAK_NITS), m1);
    return pow((c1 + c2 * powered) / (1.0 + c3 * powered), m2);
}

// scRGB to BT.2020 primaries, then through the PQ curve; what lies outside BT.2020 clips to 0
float3 PqFromScrgb(float3 scrgb) {
    float3 bt2020 = float3(dot(scrgb, float3(0.627404, 0.329283, 0.043313)), dot(scrgb, float3(0.069097, 0.919540, 0.011362)),
                           dot(scrgb, float3(0.016391, 0.088013, 0.895595)));
    return PqFromNits(max(bt2020, 0.0) * SCRGB_WHITE_NITS);
}

// For a target the capture's size: each pixel is converted where it is, with no sampling
float4 ScrgbToPqPixelMain(VertexOutput input) : SV_Target {
    return float4(PqFromScrgb(source_texture.Load(int3(input.position.xy, 0)).rgb), 1.0);
}

SamplerState linear_sampler : register(s0);

cbuffer ScaleConstants : register(b1) {
    // The capture's size in pixels
    float2 source_size;

    // Capture pixels per target pixel, along each axis
    float2 scale_ratio;

    // Samples taken along each axis, from one to four
    float2 scale_taps;
    float2 scale_unused;
};

// The average of the capture under a target pixel, from a grid of bilinear samples spread over its footprint, so thin
// lines and text survive where one sample would skip them
// An HDR picture is averaged in linear light, before the PQ curve
float3 ScaledSource(float2 target_position) {
    float2 origin = (target_position - 0.5) * scale_ratio;
    int count_x = (int)scale_taps.x;
    int count_y = (int)scale_taps.y;
    float3 sum = 0.0;
    for (int y = 0; y < count_y; y++) {
        for (int x = 0; x < count_x; x++) {
            float2 at = origin + (float2(x, y) + 0.5) * scale_ratio / scale_taps;
            sum += source_texture.SampleLevel(linear_sampler, at / source_size, 0).rgb;
        }
    }
    return sum / (scale_taps.x * scale_taps.y);
}

float4 ScalePixelMain(VertexOutput input) : SV_Target {
    return float4(ScaledSource(input.position.xy), 1.0);
}

float4 ScaleToPqPixelMain(VertexOutput input) : SV_Target {
    return float4(PqFromScrgb(ScaledSource(input.position.xy)), 1.0);
}
