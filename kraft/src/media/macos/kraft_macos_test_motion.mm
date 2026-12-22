#include <media/kraft_video_convert.h>

#import <CoreVideo/CoreVideo.h>

namespace kraft {

// A moving test picture drawn on the CPU in SDR: colour bands sliding diagonally, a square of noise in the top left
// corner, and a white square moving across
// The bands are sin((x + y / 2 + 6 * frame) * 0.015), with red, green and blue a third of a turn apart
// A table holds one period of them in half-pixel steps
// The period is rounded to a whole number of steps, which bends the wave by less than a tenth of a percent
#define KRAFT_TEST_MOTION_WAVE_STEPS 838

b32 VideoTestMotionCreate(VideoTestMotion* generator, ArenaAllocator* arena, u32 width, u32 height) {
    MemZero(generator, sizeof(*generator));
    generator->width = width & ~1u;
    generator->height = height & ~1u;
    generator->wave_length = KRAFT_TEST_MOTION_WAVE_STEPS;
    generator->wave = ArenaPushArray(arena, u8, KRAFT_TEST_MOTION_WAVE_STEPS * 3);
    for (u32 step = 0; step < KRAFT_TEST_MOTION_WAVE_STEPS; step++) {
        f32 phase = (f32)step * 6.28318531f / (f32)KRAFT_TEST_MOTION_WAVE_STEPS;
        // (1 + sin) / 2 keeps each channel between 0 and 1; stored as B, G, R, the buffer's order
        f32 red = (1.0f + sinf(phase)) * 0.5f;
        f32 green = (1.0f + sinf(phase + 2.1f)) * 0.5f;
        f32 blue = (1.0f + sinf(phase + 4.2f)) * 0.5f;
        generator->wave[step * 3 + 0] = (u8)(blue * 255.0f + 0.5f);
        generator->wave[step * 3 + 1] = (u8)(green * 255.0f + 0.5f);
        generator->wave[step * 3 + 2] = (u8)(red * 255.0f + 0.5f);
    }

    SInt32 pixel_format = kCVPixelFormatType_32BGRA;
    SInt32 buffer_width = (SInt32)generator->width;
    SInt32 buffer_height = (SInt32)generator->height;
    CFNumberRef format_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pixel_format);
    CFNumberRef width_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &buffer_width);
    CFNumberRef height_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &buffer_height);
    CFDictionaryRef no_properties = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef attributes = CFDictionaryCreateMutable(kCFAllocatorDefault, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attributes, kCVPixelBufferPixelFormatTypeKey, format_number);
    CFDictionarySetValue(attributes, kCVPixelBufferWidthKey, width_number);
    CFDictionarySetValue(attributes, kCVPixelBufferHeightKey, height_number);
    CFDictionarySetValue(attributes, kCVPixelBufferIOSurfacePropertiesKey, no_properties);
    CVPixelBufferPoolRef pool = nullptr;
    CVReturn made = CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, attributes, &pool);
    CFRelease(attributes);
    CFRelease(no_properties);
    CFRelease(height_number);
    CFRelease(width_number);
    CFRelease(format_number);
    if (made != kCVReturnSuccess) {
        KERROR("[test motion] no buffers for a %ux%u picture: %d", generator->width, generator->height, (int)made);
        return false;
    }
    generator->pool = (void*)pool;
    return true;
}

void VideoTestMotionRender(VideoTestMotion* generator, u32 frame_index) {
    if (generator->pixel_buffer) {
        CVPixelBufferRelease((CVPixelBufferRef)generator->pixel_buffer);
        generator->pixel_buffer = nullptr;
    }
    CVPixelBufferRef buffer = nullptr;
    if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, (CVPixelBufferPoolRef)generator->pool, &buffer) != kCVReturnSuccess) {
        return;
    }
    CVPixelBufferLockBaseAddress(buffer, 0);
    u8* rows = (u8*)CVPixelBufferGetBaseAddress(buffer);
    u64 pitch = CVPixelBufferGetBytesPerRow(buffer);
    u32 steps = generator->wave_length;
    u32 square_left = (u32)fmodf((f32)frame_index * 7.0f, 900.0f) + 450;
    for (u32 y = 0; y < generator->height; y++) {
        u8* row = rows + (u64)y * pitch;
        // The table index, in half pixels: 2x + y + 12 * frame
        u32 row_step = (y + 12u * frame_index) % steps;
        for (u32 x = 0; x < generator->width; x++) {
            u8* pixel = row + (u64)x * 4;
            if (x < 400 && y < 400) {
                u32 hashed = x * 374761393u + y * 668265263u + frame_index * 2246822519u;
                hashed = (hashed ^ (hashed >> 13)) * 1274126177u;
                hashed = hashed ^ (hashed >> 16);
                // Grey noise up to three quarters of white
                u32 grey = ((hashed & 0xFFFFu) * 191u) / 65535u;
                pixel[0] = (u8)grey;
                pixel[1] = (u8)grey;
                pixel[2] = (u8)grey;
            } else if (x >= square_left && x < square_left + 160 && y >= 120 && y < 280) {
                pixel[0] = 255;
                pixel[1] = 255;
                pixel[2] = 255;
            } else {
                const u8* colour = generator->wave + ((row_step + 2 * x) % steps) * 3;
                pixel[0] = colour[0];
                pixel[1] = colour[1];
                pixel[2] = colour[2];
            }
            pixel[3] = 255;
        }
    }
    CVPixelBufferUnlockBaseAddress(buffer, 0);
    generator->pixel_buffer = (void*)buffer;
}

void VideoTestMotionDestroy(VideoTestMotion* generator) {
    if (generator->pixel_buffer) {
        CVPixelBufferRelease((CVPixelBufferRef)generator->pixel_buffer);
    }
    if (generator->pool) {
        CVPixelBufferPoolRelease((CVPixelBufferPoolRef)generator->pool);
    }
    generator->pixel_buffer = nullptr;
    generator->pool = nullptr;
}

} // namespace kraft
