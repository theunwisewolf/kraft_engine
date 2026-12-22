#include <media/kraft_audio_capture.h>

#import <CoreAudio/CoreAudioTypes.h>
#import <CoreMedia/CoreMedia.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

// Captured through ScreenCaptureKit, which has no audio-only stream - a stream of the main display with its sound, excluding this process,
// The video frames are 2x2, at most one a second, and thrown away
// The sound lands in a ring that SystemAudioCaptureTake empties
// Never log from the receiver's queue: it has no kraft thread context, and logging needs one for scratch memory

namespace kraft {

// Half a second of sound waits for SystemAudioCaptureTake; what comes on top of that pushes the oldest out
#define KRAFT_AUDIO_CAPTURE_RING_FRAMES 24000

struct SystemAudioCapture {
    void* stream;
    void* receiver;
    void* queue;
    Mutex mutex;
    Semaphore arrived;
    f32* ring;
    u32 ring_start;
    u32 ring_count;
    u32 frames_pushed_out;
    // If the capture sound isn't two channels of floats at 48kHZ, it is deemed unusable
    b32 format_unusable;
    f64 format_rate;
    u32 format_channels;
    b32 format_told;
    b32 stopped;
};

} // namespace kraft

@interface KraftSoundReceiver : NSObject <SCStreamOutput, SCStreamDelegate> {
  @public
    // Touched only on `queue`, and null once the capture has closed
    kraft::SystemAudioCapture* capture;
    dispatch_queue_t queue;
}
@end

@implementation KraftSoundReceiver
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (type != SCStreamOutputTypeAudio) {
        return;
    }

    kraft::SystemAudioCapture* target = capture;
    if (!target || !CMSampleBufferIsValid(sample)) {
        return;
    }

    CMAudioFormatDescriptionRef description = (CMAudioFormatDescriptionRef)CMSampleBufferGetFormatDescription(sample);
    const AudioStreamBasicDescription* format = description ? CMAudioFormatDescriptionGetStreamBasicDescription(description) : nullptr;
    if (!format) {
        return;
    }

    b32 floats = (format->mFormatFlags & kAudioFormatFlagIsFloat) && format->mBitsPerChannel == 32;
    b32 planar = (format->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    u32 channels = format->mChannelsPerFrame;
    if (!floats || channels < 1 || channels > 2 || (u32)format->mSampleRate != KRAFT_AUDIO_CAPTURE_RATE) {
        kraft::MutexLock(&target->mutex);
        target->format_unusable = true;
        target->format_rate = format->mSampleRate;
        target->format_channels = channels;
        kraft::MutexUnlock(&target->mutex);
        return;
    }

    // The buffers, one for each channel when they are planar
    struct {
        AudioBufferList list;
        AudioBuffer more[1];
    } buffers;
    CMBlockBufferRef block = nullptr;
    OSStatus status = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sample, nullptr, &buffers.list, sizeof(buffers), nullptr, nullptr,
                                                                              kCMSampleBufferFlag_AudioBufferList_Assure16ByteAlignment, &block);
    if (status != noErr) {
        return;
    }

    u32 frames = (u32)CMSampleBufferGetNumSamples(sample);
    const f32* left = nullptr;
    const f32* right = nullptr;
    u32 step = 1;
    if (planar) {
        left = (const f32*)buffers.list.mBuffers[0].mData;
        right = buffers.list.mNumberBuffers > 1 ? (const f32*)buffers.list.mBuffers[1].mData : left;
        u32 held = (u32)(buffers.list.mBuffers[0].mDataByteSize / sizeof(f32));
        frames = frames < held ? frames : held;
    } else {
        left = (const f32*)buffers.list.mBuffers[0].mData;
        right = channels > 1 ? left + 1 : left;
        step = channels;
        u32 held = (u32)(buffers.list.mBuffers[0].mDataByteSize / (sizeof(f32) * channels));
        frames = frames < held ? frames : held;
    }

    if (left && right && frames > 0) {
        kraft::MutexLock(&target->mutex);
        for (u32 index = 0; index < frames; index++) {
            if (target->ring_count == KRAFT_AUDIO_CAPTURE_RING_FRAMES) {
                target->ring_start = (target->ring_start + 1) % KRAFT_AUDIO_CAPTURE_RING_FRAMES;
                target->ring_count--;
                target->frames_pushed_out++;
            }
            u32 at = (target->ring_start + target->ring_count) % KRAFT_AUDIO_CAPTURE_RING_FRAMES;
            target->ring[at * 2] = left[(u64)index * step];
            target->ring[at * 2 + 1] = right[(u64)index * step];
            target->ring_count++;
        }
        kraft::MutexUnlock(&target->mutex);
        kraft::SemaphoreDrop(target->arrived, 1);
    }
    CFRelease(block);
}

// Said on a queue of ScreenCaptureKit's, so it is passed to the receiver's own, where the capture may be touched
- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    dispatch_async(queue, ^{
      kraft::SystemAudioCapture* target = capture;
      if (!target) {
          return;
      }
      kraft::MutexLock(&target->mutex);
      target->stopped = true;
      kraft::MutexUnlock(&target->mutex);
      kraft::SemaphoreDrop(target->arrived, 1);
    });
}
@end

namespace kraft {

static b32 SoundWait(dispatch_semaphore_t done, f64 seconds) {
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (i64)(seconds * 1e9))) == 0;
}

static void SoundForget(SystemAudioCapture* capture) {
    if (capture->stream) {
        [(SCStream*)capture->stream release];
    }

    if (capture->receiver) {
        [(KraftSoundReceiver*)capture->receiver release];
    }

    if (capture->queue) {
        dispatch_release((dispatch_queue_t)capture->queue);
    }

    SemaphoreDestroy(capture->arrived);
    MutexDestroy(&capture->mutex);
    capture->stream = nullptr;
    capture->receiver = nullptr;
    capture->queue = nullptr;
}

b32 SystemAudioCaptureAvailable() {
    return true;
}

SystemAudioCapture* SystemAudioCaptureOpen(ArenaAllocator* arena) {
    if (!CGPreflightScreenCaptureAccess()) {
        KERROR("[sound] what this Mac plays cannot be captured without the permission to record the screen");
        return nullptr;
    }

    SystemAudioCapture* capture = ArenaPush(arena, SystemAudioCapture);
    capture->ring = ArenaPushArray(arena, f32, KRAFT_AUDIO_CAPTURE_RING_FRAMES * KRAFT_AUDIO_CAPTURE_CHANNELS);
    MutexCreate(&capture->mutex);
    capture->arrived = SemaphoreCreate(0, 1u << 20);

    b32 started = false;
    @autoreleasepool {
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block SCShareableContent* content = nil;
        __block NSError* content_error = nil;
        [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                   onScreenWindowsOnly:YES
                                                     completionHandler:^(SCShareableContent* shareable, NSError* error) {
                                                       content = [shareable retain];
                                                       content_error = [error retain];
                                                       dispatch_semaphore_signal(done);
                                                     }];
        if (!SoundWait(done, 5.0) || !content || content.displays.count == 0) {
            KERROR("[sound] ScreenCaptureKit offers no display to take the sound with: %s",
                   content_error ? content_error.localizedDescription.UTF8String : "no answer");
        } else {
            // The sound is the whole Mac's whichever display the stream is of
            SCDisplay* display = content.displays[0];
            for (SCDisplay* candidate in content.displays) {
                if (candidate.displayID == CGMainDisplayID()) {
                    display = candidate;
                }
            }

            SCContentFilter* filter = [[[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]] autorelease];
            SCStreamConfiguration* configuration = [[[SCStreamConfiguration alloc] init] autorelease];
            configuration.capturesAudio = YES;
            configuration.excludesCurrentProcessAudio = YES;
            configuration.sampleRate = KRAFT_AUDIO_CAPTURE_RATE;
            configuration.channelCount = KRAFT_AUDIO_CAPTURE_CHANNELS;
            configuration.width = 2;
            configuration.height = 2;
            configuration.minimumFrameInterval = CMTimeMake(1, 1);
            configuration.queueDepth = 3;
            configuration.showsCursor = NO;

            KraftSoundReceiver* receiver = [[KraftSoundReceiver alloc] init];
            dispatch_queue_t queue = dispatch_queue_create("kraft.sound_capture", DISPATCH_QUEUE_SERIAL);
            receiver->capture = capture;
            receiver->queue = queue;
            capture->receiver = (void*)receiver;
            capture->queue = (void*)queue;
            SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:configuration delegate:receiver];
            capture->stream = (void*)stream;

            // The pictures are taken too, on the same queue, since a stream that has nowhere to put them complains
            // of each one; the receiver just drops them
            NSError* error = nil;
            if ([stream addStreamOutput:receiver type:SCStreamOutputTypeAudio sampleHandlerQueue:queue error:&error] &&
                [stream addStreamOutput:receiver type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&error]) {
                dispatch_semaphore_t start_done = dispatch_semaphore_create(0);
                __block NSError* start_error = nil;
                [stream startCaptureWithCompletionHandler:^(NSError* start) {
                  start_error = [start retain];
                  dispatch_semaphore_signal(start_done);
                }];
                started = SoundWait(start_done, 5.0) && !start_error;
                if (!started) {
                    KERROR("[sound] the capture of what this Mac plays did not start: %s",
                           start_error ? start_error.localizedDescription.UTF8String : "no answer");
                }
                [start_error release];
                dispatch_release(start_done);
            } else {
                KERROR("[sound] the stream takes no sound: %s", error.localizedDescription.UTF8String);
            }
        }
        [content release];
        [content_error release];
        dispatch_release(done);
    }

    if (!started) {
        SoundForget(capture);
        return nullptr;
    }

    KINFO("[sound] Capturing audio at %u Hz in %u channels", KRAFT_AUDIO_CAPTURE_RATE, KRAFT_AUDIO_CAPTURE_CHANNELS);
    return capture;
}

u32 SystemAudioCaptureTake(SystemAudioCapture* capture, u32 timeout_milliseconds, f32* out_samples, u32 capacity_frames) {
    MutexLock(&capture->mutex);
    b32 waiting = capture->ring_count == 0 && !capture->stopped;
    MutexUnlock(&capture->mutex);
    if (waiting) {
        SemaphoreTake(capture->arrived, timeout_milliseconds);
    }

    MutexLock(&capture->mutex);
    u32 taken = capture->ring_count < capacity_frames ? capture->ring_count : capacity_frames;
    for (u32 index = 0; index < taken; index++) {
        u32 at = (capture->ring_start + index) % KRAFT_AUDIO_CAPTURE_RING_FRAMES;
        out_samples[index * 2] = capture->ring[at * 2];
        out_samples[index * 2 + 1] = capture->ring[at * 2 + 1];
    }

    capture->ring_start = (capture->ring_start + taken) % KRAFT_AUDIO_CAPTURE_RING_FRAMES;
    capture->ring_count -= taken;
    b32 tell_format = capture->format_unusable && !capture->format_told;
    capture->format_told |= tell_format;
    f64 rate = capture->format_rate;
    u32 channels = capture->format_channels;
    MutexUnlock(&capture->mutex);
    if (tell_format) {
        KERROR("[sound] Captured audio came as %u channels at %.0f Hz, not as asked, ignoring", channels, rate);
    }

    return taken;
}

void SystemAudioCaptureClose(SystemAudioCapture* capture) {
    if (!capture || !capture->stream) {
        return;
    }

    SCStream* stream = (SCStream*)capture->stream;
    KraftSoundReceiver* receiver = (KraftSoundReceiver*)capture->receiver;
    dispatch_queue_t queue = (dispatch_queue_t)capture->queue;
    dispatch_sync(queue, ^{
      receiver->capture = nullptr;
    });

    [stream stopCaptureWithCompletionHandler:^(NSError*) {
      [stream release];
      [receiver release];
      dispatch_release(queue);
    }];

    capture->stream = nullptr;
    capture->receiver = nullptr;
    capture->queue = nullptr;
    SemaphoreDestroy(capture->arrived);
    MutexDestroy(&capture->mutex);
}

} // namespace kraft
