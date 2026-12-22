#include <media/kraft_media_base.h>

#import <Metal/Metal.h>

namespace kraft {

b32 MediaCreateDevice(u32 adapter_index, MediaDevice** out_device, MediaContext** out_context) {
    *out_device = nullptr;
    *out_context = nullptr;
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) {
        KERROR("[media] this Mac has no Metal device");
        return false;
    }

    id<MTLCommandQueue> queue = [device newCommandQueue];
    if (!queue) {
        KERROR("[media] the Metal device gave no command queue");
        [device release];

        return false;
    }

    *out_device = (MediaDevice*)(void*)device;
    *out_context = (MediaContext*)(void*)queue;

    return true;
}

void MediaReleaseDevice(MediaDevice* device, MediaContext* context) {
    if (context) {
        [(id<MTLCommandQueue>)(void*)context release];
    }

    if (device) {
        [(id<MTLDevice>)(void*)device release];
    }
}

} // namespace kraft
