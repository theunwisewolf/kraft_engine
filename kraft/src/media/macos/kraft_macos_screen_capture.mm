#include <media/kraft_screen_capture.h>

#import <Cocoa/Cocoa.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

// Screen capture on the Mac through ScreenCaptureKit, in SDR for now
// ScreenCaptureKit hands each new image to KraftCaptureReceiver on the receiver's queue; the latest waits in the
// capture until ScreenCaptureAcquire takes it
// Never log from that queue: it has no kraft thread context, and logging needs one for scratch memory

// The stream's output and delegate: keeps the latest image for ScreenCaptureAcquire, and notes when the stream stops
// by itself, as when the display goes away or the person takes the permission back
@interface KraftCaptureReceiver : NSObject <SCStreamOutput, SCStreamDelegate> {
  @public
    // Touched only on `queue`; null once the capture has closed
    kraft::ScreenCapture* capture;
    dispatch_queue_t queue;
}
@end

@implementation KraftCaptureReceiver
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (type != SCStreamOutputTypeScreen) {
        return;
    }

    // Only a complete frame carries a new image; idle, blank and suspended frames carry none
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (!attachments || CFArrayGetCount(attachments) == 0) {
        return;
    }

    NSDictionary* info = (NSDictionary*)CFArrayGetValueAtIndex(attachments, 0);
    NSNumber* status = info[SCStreamFrameInfoStatus];
    CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample);
    if (!status || status.integerValue != SCFrameStatusComplete || !image) {
        return;
    }

    kraft::ScreenCapture* target = capture;
    if (!target) {
        return;
    }

    kraft::MutexLock(&target->mutex);
    if (target->latest) {
        CVPixelBufferRelease((CVPixelBufferRef)target->latest);
    }

    target->latest = CVPixelBufferRetain(image);
    target->latest_seconds = kraft::Platform::GetAbsoluteTime();
    target->latest_unseen = true;
    kraft::MutexUnlock(&target->mutex);
    kraft::SemaphoreDrop(target->arrived, 1);
}

// Called on a queue of ScreenCaptureKit's, so the work moves to `queue`, the only place `capture` may be touched
- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    dispatch_async(queue, ^{
      kraft::ScreenCapture* target = capture;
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

const char* ScreenPixelFormatName(ScreenPixelFormat format) {
    switch (format) {
        case SCREEN_PIXEL_FORMAT_BGRA8:        return "BGRA8";
        case SCREEN_PIXEL_FORMAT_RGBA16_FLOAT: return "RGBA16F";
        case SCREEN_PIXEL_FORMAT_NV12:         return "NV12";
        default:                               return "none";
    }
}

u32 ScreenListOutputs(ScreenOutput* outputs, u32 capacity) {
    CGDirectDisplayID ids[KRAFT_SCREEN_MAX_OUTPUTS];
    u32 count = 0;
    if (CGGetActiveDisplayList(KRAFT_SCREEN_MAX_OUTPUTS, ids, &count) != kCGErrorSuccess) {
        return 0;
    }

    u32 written = 0;
    for (u32 index = 0; index < count && written < capacity; index++) {
        CGDirectDisplayID id = ids[index];

        // A display that mirrors another shows nothing of its own
        if (CGDisplayMirrorsDisplay(id) != kCGNullDirectDisplay) {
            continue;
        }

        ScreenOutput* output = &outputs[written];
        MemZero(output, sizeof(*output));
        output->output_index = id;
        CGRect bounds = CGDisplayBounds(id);
        output->x = (i32)bounds.origin.x;
        output->y = (i32)bounds.origin.y;
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(id);
        output->width = mode ? (u32)CGDisplayModeGetPixelWidth(mode) : (u32)CGDisplayPixelsWide(id);
        output->height = mode ? (u32)CGDisplayModeGetPixelHeight(mode) : (u32)CGDisplayPixelsHigh(id);

        if (mode) {
            CGDisplayModeRelease(mode);
        }

        output->bits_per_color = 8;
        output->primary = CGDisplayIsMain(id);
        kraft_snprintf(output->output_name, sizeof(output->output_name), "Display %u", written + 1);
        kraft_snprintf(output->adapter_name, sizeof(output->adapter_name), "%s", CGDisplayIsBuiltin(id) ? "built in" : "connected");
        written++;
    }
    return written;
}

b32 ScreenCaptureAllowed(b32 ask) {
    if (CGPreflightScreenCaptureAccess()) {
        return true;
    }

    if (ask) {
        CGRequestScreenCaptureAccess();
    }

    return false;
}

// Waits at most `seconds` for a ScreenCaptureKit completion handler to signal `done`; returns false on timeout
static b32 CaptureWait(dispatch_semaphore_t done, f64 seconds) {
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (i64)(seconds * 1e9))) == 0;
}

// Takes a ScreenCaptureKit screenshot at the thumbnail's size and draws it into rows of 8-bit sRGB RGBA
// Returns false before macOS 14, without the permission to record the screen, or when no screenshot comes in time
b32 ScreenThumbnail(const ScreenOutput* output, u32 max_width, u32 max_height, u8* out_rgba, u32* out_width, u32* out_height) {
    if (output->width == 0 || output->height == 0 || max_width == 0 || max_height == 0 || !CGPreflightScreenCaptureAccess()) {
        return false;
    }

    if (@available(macOS 14.0, *)) {
        f64 scale = (f64)max_width / (f64)output->width;
        if ((f64)max_height / (f64)output->height < scale) {
            scale = (f64)max_height / (f64)output->height;
        }

        if (scale > 1.0) {
            scale = 1.0;
        }

        u32 width = (u32)((f64)output->width * scale + 0.5);
        u32 height = (u32)((f64)output->height * scale + 0.5);
        width = width > 0 ? width : 1;
        height = height > 0 ? height : 1;

        b32 drawn = false;
        @autoreleasepool {
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            __block SCShareableContent* content = nil;
            [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:^(SCShareableContent* shareable, NSError*) {
                                                           content = [shareable retain];
                                                           dispatch_semaphore_signal(done);
                                                         }];
            SCDisplay* display = nil;
            if (CaptureWait(done, 2.0) && content) {
                for (SCDisplay* candidate in content.displays) {
                    if (candidate.displayID == output->output_index) {
                        display = candidate;
                    }
                }
            }

            __block CGImageRef image = nullptr;
            if (display) {
                SCContentFilter* filter = [[[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]] autorelease];
                SCStreamConfiguration* configuration = [[[SCStreamConfiguration alloc] init] autorelease];
                configuration.width = width;
                configuration.height = height;
                configuration.showsCursor = NO;
                dispatch_semaphore_t shot = dispatch_semaphore_create(0);
                [SCScreenshotManager captureImageWithFilter:filter
                                              configuration:configuration
                                          completionHandler:^(CGImageRef taken, NSError*) {
                                            image = taken ? CGImageRetain(taken) : nullptr;
                                            dispatch_semaphore_signal(shot);
                                          }];
                if (!CaptureWait(shot, 2.0)) {
                    image = nullptr;
                }
                dispatch_release(shot);
            }

            if (image) {
                CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGContextRef context = CGBitmapContextCreate(out_rgba, width, height, 8, (size_t)width * 4, space,
                                                             (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
                if (context) {
                    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
                    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
                    CGContextRelease(context);
                    drawn = true;
                }
                CGColorSpaceRelease(space);
                CGImageRelease(image);
            }
            [content release];
            dispatch_release(done);
        }

        if (drawn) {
            *out_width = width;
            *out_height = height;
        }

        return drawn;
    }

    return false;
}

// Releases what the capture holds and zeroes it; a running stream must be handed off first, as ScreenCaptureClose does
static void CaptureForget(ScreenCapture* capture) {
    if (capture->stream) {
        [(SCStream*)capture->stream release];
    }

    if (capture->receiver) {
        [(KraftCaptureReceiver*)capture->receiver release];
    }

    if (capture->queue) {
        dispatch_release((dispatch_queue_t)capture->queue);
    }

    if (capture->latest) {
        CVPixelBufferRelease((CVPixelBufferRef)capture->latest);
    }

    if (capture->held) {
        CVPixelBufferRelease((CVPixelBufferRef)capture->held);
    }

    SemaphoreDestroy(capture->arrived);
    MutexDestroy(&capture->mutex);
    MemZero(capture, sizeof(*capture));
}

b32 ScreenCaptureOpen(ScreenCapture* capture, const ScreenOutput* output, MediaDevice* device, u32 width, u32 height) {
    MemZero(capture, sizeof(*capture));
    capture->output = *output;
    capture->pixel_format = SCREEN_PIXEL_FORMAT_NV12;

    // The size asked for when it fits inside the display, otherwise the display's; always even, as the encoder needs
    b32 smaller = width > 0 && height > 0 && width <= output->width && height <= output->height;
    capture->width = (smaller ? width : output->width) & ~1u;
    capture->height = (smaller ? height : output->height) & ~1u;
    MutexCreate(&capture->mutex);
    capture->arrived = SemaphoreCreate(0, 1u << 20);

    b32 started = false;
    @autoreleasepool {
        // Finds the display among those ScreenCaptureKit offers; asking needs the permission to record the screen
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
        if (!CaptureWait(done, 5.0) || !content) {
            KERROR("[capture] ScreenCaptureKit lists no displays: %s", content_error ? content_error.localizedDescription.UTF8String : "no answer");
        }

        SCDisplay* display = nil;
        for (SCDisplay* candidate in content.displays) {
            if (candidate.displayID == output->output_index) {
                display = candidate;
            }
        }

        if (content && !display) {
            KERROR("[capture] display %u is not among those ScreenCaptureKit offers", output->output_index);
        }

        if (display) {
            SCContentFilter* filter = [[[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]] autorelease];
            SCStreamConfiguration* configuration = [[[SCStreamConfiguration alloc] init] autorelease];
            configuration.width = capture->width;
            configuration.height = capture->height;
            configuration.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
            configuration.colorMatrix = kCGDisplayStreamYCbCrMatrix_ITU_R_709_2;
            configuration.colorSpaceName = kCGColorSpaceITUR_709;
            configuration.minimumFrameInterval = CMTimeMake(1, 60);
            configuration.queueDepth = 4;
            configuration.showsCursor = YES;

            KraftCaptureReceiver* receiver = [[KraftCaptureReceiver alloc] init];
            dispatch_queue_t queue = dispatch_queue_create("kraft.screen_capture", DISPATCH_QUEUE_SERIAL);
            receiver->capture = capture;
            receiver->queue = queue;
            capture->receiver = (void*)receiver;
            capture->queue = (void*)queue;
            SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:configuration delegate:receiver];
            capture->stream = (void*)stream;

            NSError* error = nil;
            if ([stream addStreamOutput:receiver type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&error]) {
                dispatch_semaphore_t start_done = dispatch_semaphore_create(0);
                __block NSError* start_error = nil;
                [stream startCaptureWithCompletionHandler:^(NSError* start) {
                  start_error = [start retain];
                  dispatch_semaphore_signal(start_done);
                }];
                started = CaptureWait(start_done, 5.0) && !start_error;
                if (!started) {
                    KERROR("[capture] the display's capture did not start: %s", start_error ? start_error.localizedDescription.UTF8String : "no answer");
                }
                [start_error release];
                dispatch_release(start_done);
            } else {
                KERROR("[capture] the stream takes no images: %s", error.localizedDescription.UTF8String);
            }
        }
        [content release];
        [content_error release];
        dispatch_release(done);
    }

    if (!started) {
        CaptureForget(capture);
        return false;
    }

    KINFO("[capture] %s, %ux%u, through ScreenCaptureKit in %s", output->output_name, capture->width, capture->height,
          ScreenPixelFormatName(capture->pixel_format));
    return true;
}

ScreenCaptureStatus ScreenCaptureAcquire(ScreenCapture* capture, u32 timeout_milliseconds, ScreenFrame* out_frame) {
    MemZero(out_frame, sizeof(*out_frame));
    ScreenCaptureRelease(capture);
    f64 started = Platform::GetAbsoluteTime();
    for (;;) {
        MutexLock(&capture->mutex);
        b32 stopped = capture->stopped;
        b32 unseen = capture->latest_unseen && capture->latest;
        if (unseen) {
            capture->held = (void*)CVPixelBufferRetain((CVPixelBufferRef)capture->latest);
            capture->latest_unseen = false;
            out_frame->present_seconds = capture->latest_seconds;
        }

        MutexUnlock(&capture->mutex);
        if (stopped) {
            KWARN("[capture] The display's capture stopped by itself");
            return SCREEN_CAPTURE_LOST;
        }

        if (unseen) {
            break;
        }

        f64 waited = (Platform::GetAbsoluteTime() - started) * 1000.0;
        if (waited >= (f64)timeout_milliseconds || !SemaphoreTake(capture->arrived, (u64)((f64)timeout_milliseconds - waited))) {
            return SCREEN_CAPTURE_TIMEOUT;
        }
    }

    capture->holds_frame = true;
    out_frame->pixel_buffer = capture->held;
    out_frame->acquired_seconds = Platform::GetAbsoluteTime();
    out_frame->accumulated_frames = 1;

    return SCREEN_CAPTURE_FRAME;
}

void ScreenCaptureRelease(ScreenCapture* capture) {
    if (capture->held) {
        CVPixelBufferRelease((CVPixelBufferRef)capture->held);
        capture->held = nullptr;
    }

    capture->holds_frame = false;
}

// Stops the capture without waiting for the stream to stop
// ScreenCaptureKit reports the stop on a thread of its choosing, often the main one, which is often the one closing:
// waiting held the window still for the five seconds the wait allowed
// The receiver lets go of the capture first, on its queue, after any image already on its way has landed, so nothing
// writes into a capture that is gone; the stream, receiver and queue are released once the stream has stopped
void ScreenCaptureClose(ScreenCapture* capture) {
    if (!capture->stream) {
        return;
    }

    SCStream* stream = (SCStream*)capture->stream;
    KraftCaptureReceiver* receiver = (KraftCaptureReceiver*)capture->receiver;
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
    CaptureForget(capture);
}

} // namespace kraft
