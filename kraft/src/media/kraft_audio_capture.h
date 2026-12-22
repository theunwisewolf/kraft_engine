#pragma once

#include <media/kraft_media_base.h>

// For capturing the sound the machine is playing excluding the current running process
// On Windows we use WASAPI's loopback of every process except the current one, which Windows 10 build 20348 and Windows 11 offer
// On the Mac it is ScreenCaptureKit's sound, which asks the same permission as recording the screen

namespace kraft {

#define KRAFT_AUDIO_CAPTURE_RATE 48000
#define KRAFT_AUDIO_CAPTURE_CHANNELS 2

struct SystemAudioCapture;

// Whether this system can capture what it plays including the support for excluding the current process
b32 SystemAudioCaptureAvailable();

// Starts capturing, at 48 kHz in two channels
// Returns null when the system cannot, or will not without the person's permission
// The reason is logged in case of failure
SystemAudioCapture* SystemAudioCaptureOpen(ArenaAllocator* arena);

// Waits up to `timeout_milliseconds` for sound, then writes what has come into `out_samples` as interleaved floats,
// a left and a right for each frame, up to `capacity_frames`
// Returns how many frames were written
// Blocks until there is something to capture
u32 SystemAudioCaptureTake(SystemAudioCapture* capture, u32 timeout_milliseconds, f32* out_samples, u32 capacity_frames);

void SystemAudioCaptureClose(SystemAudioCapture* capture);

} // namespace kraft
