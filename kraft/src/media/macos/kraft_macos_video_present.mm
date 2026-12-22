#include <media/kraft_video_present.h>

#import <Cocoa/Cocoa.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

// The view a presenter draws into, laid over the window's content view and filling it
// Its backing layer is the Metal layer from the start, as MTKView's is, so the content view stays as GLFW made it
// It takes no events, so they all reach the content view, where GLFW reads them
@interface KraftVideoView : NSView {
    CAMetalLayer* metal_layer;
}
- (instancetype)initWithFrame:(NSRect)frame metalLayer:(CAMetalLayer*)layer;
@end

@implementation KraftVideoView
- (instancetype)initWithFrame:(NSRect)frame metalLayer:(CAMetalLayer*)layer {
    self = [super initWithFrame:frame];
    if (self) {
        metal_layer = [layer retain];
        self.wantsLayer = YES;
    }
    return self;
}
- (void)dealloc {
    [metal_layer release];
    [super dealloc];
}
- (CALayer*)makeBackingLayer {
    return metal_layer;
}
- (BOOL)wantsUpdateLayer {
    return YES;
}
- (void)updateLayer {
}
- (BOOL)isOpaque {
    return YES;
}
- (NSView*)hitTest:(NSPoint)point {
    return nil;
}
@end

namespace kraft {

// The presenter's shaders, compiled when a presenter opens: a triangle that covers the viewport, and a pixel shader
// that turns the picture's two planes into RGB, tone-mapping an HDR picture for an sRGB layer
// `uv_scale` and `uv_offset` pick the picture out of a buffer that may be larger than it
static const char* g_present_metal_source = R"(
#include <metal_stdlib>
using namespace metal;

struct PresentConstants {
    float code_scale;
    float luma_offset;
    float luma_range;
    float chroma_offset;
    float chroma_range;
    float matrix_is_bt2020;
    float tone_map;
    float white_nits;
    float peak_nits;
    float uv_scale_x;
    float uv_scale_y;
    float uv_offset_x;
    float uv_offset_y;
};

struct PresentVertex {
    float4 position [[position]];
    float2 uv;
};

vertex PresentVertex PresentVertexMain(uint vertex_id [[vertex_id]]) {
    float2 corner = float2((vertex_id << 1) & 2, vertex_id & 2);
    PresentVertex output;
    output.position = float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = corner;
    return output;
}

static float3 NitsFromPq(float3 pq) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 powered = pow(saturate(pq), float3(1.0 / m2));
    return pow(max(powered - c1, float3(0.0)) / (c2 - c3 * powered), float3(1.0 / m1)) * 10000.0;
}

static float3 SrgbFromLinear(float3 linear_color) {
    float3 low = linear_color * 12.92;
    float3 high = 1.055 * pow(linear_color, float3(1.0 / 2.4)) - 0.055;
    return mix(low, high, step(float3(0.0031308), linear_color));
}

static float ToneMapLuminance(float luminance, float peak) {
    const float knee = 0.75;
    if (luminance <= knee) {
        return luminance;
    }
    float along = saturate((luminance - knee) / (peak - knee));
    float steepness = (peak - knee) / (1.0 - knee);
    return knee + (1.0 - knee) * (1.0 - pow(1.0 - along, steepness));
}

fragment float4 PresentPixelMain(PresentVertex input [[stage_in]], texture2d<float> luma_texture [[texture(0)]],
                                 texture2d<float> chroma_texture [[texture(1)]], sampler linear_sampler [[sampler(0)]],
                                 constant PresentConstants& constants [[buffer(0)]]) {
    float2 uv = input.uv * float2(constants.uv_scale_x, constants.uv_scale_y) + float2(constants.uv_offset_x, constants.uv_offset_y);
    float luma_code = luma_texture.sample(linear_sampler, uv).r * constants.code_scale;
    float2 chroma_code = chroma_texture.sample(linear_sampler, uv).rg * constants.code_scale;
    float y = (luma_code - constants.luma_offset) / constants.luma_range;
    float2 c = (chroma_code - constants.chroma_offset) / constants.chroma_range;

    float3 rgb;
    if (constants.matrix_is_bt2020 > 0.5) {
        rgb = float3(y + 1.4746 * c.y, y - 0.16455 * c.x - 0.57135 * c.y, y + 1.8814 * c.x);
    } else {
        rgb = float3(y + 1.5748 * c.y, y - 0.18732 * c.x - 0.46812 * c.y, y + 1.8556 * c.x);
    }
    rgb = saturate(rgb);

    if (constants.tone_map > 0.5) {
        float3 nits = NitsFromPq(rgb);
        float3 bt709 = float3(dot(nits, float3(1.660491, -0.587641, -0.072850)), dot(nits, float3(-0.124550, 1.132900, -0.008349)),
                              dot(nits, float3(-0.018151, -0.100579, 1.118730)));
        bt709 = max(bt709, float3(0.0)) / constants.white_nits;
        float luminance = dot(bt709, float3(0.2126, 0.7152, 0.0722));
        if (luminance > 0.0) {
            bt709 *= ToneMapLuminance(luminance, constants.peak_nits / constants.white_nits) / luminance;
        }
        rgb = SrgbFromLinear(saturate(bt709));
    }
    return float4(rgb, 1.0);
}
)";

static id<MTLRenderPipelineState> PresenterMakePipeline(id<MTLDevice> device, id<MTLLibrary> library, MTLPixelFormat format) {
    id<MTLFunction> vertex_function = [library newFunctionWithName:@"PresentVertexMain"];
    id<MTLFunction> fragment_function = [library newFunctionWithName:@"PresentPixelMain"];
    MTLRenderPipelineDescriptor* descriptor = [[MTLRenderPipelineDescriptor alloc] init];
    descriptor.vertexFunction = vertex_function;
    descriptor.fragmentFunction = fragment_function;
    descriptor.colorAttachments[0].pixelFormat = format;
    NSError* error = nil;
    id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
    if (!pipeline) {
        KERROR("[present] no pipeline to draw a picture with: %s", error ? error.localizedDescription.UTF8String : "no reason given");
    }
    [descriptor release];
    [fragment_function release];
    [vertex_function release];

    return pipeline;
}

// The drawing thread has no run loop, so a Core Animation transaction it opens is never committed by itself
// Taking a drawable opens one, and until it is committed the window server sees no frame: the window stayed empty
// So the drawing thread flushes the transaction after making the layer and after each frame
// Everything else about the layer is changed on the main thread, as AppKit does; the drawing thread only takes
// drawables from it

// Sets the layer up for HDR (PQ BT.2020 with extended dynamic range) or for sRGB
// An HDR layer shows above SDR white as far as the display can; the system brings the rest down to what the display
// can show, using HDR10 metadata that puts the peak at `peak_nits` and SDR white at `white_nits`
static void PresenterSetUpLayer(CAMetalLayer* layer, b32 hdr, f32 white_nits, f32 peak_nits) {
    CGColorSpaceRef space = CGColorSpaceCreateWithName(hdr ? kCGColorSpaceITUR_2100_PQ : kCGColorSpaceSRGB);
    layer.pixelFormat = hdr ? MTLPixelFormatBGR10A2Unorm : MTLPixelFormatBGRA8Unorm;
    layer.colorspace = space;
    CGColorSpaceRelease(space);
    layer.wantsExtendedDynamicRangeContent = hdr ? YES : NO;
    layer.EDRMetadata = hdr ? [CAEDRMetadata HDR10MetadataWithMinLuminance:0.005f maxLuminance:peak_nits opticalOutputScale:white_nits] : nil;
    KINFO("[present] %s", hdr ? "PQ BT.2020 with extended dynamic range" : "sRGB");
}

b32 VideoPresenterOpen(VideoPresenter* present, Window* window, MediaDevice* device, MediaContext* context, const VideoPresenterOptions* options) {
    MemZero(present, sizeof(*present));
    present->window = window;
    present->device = device;
    present->context = context;
    present->options = *options;

    @autoreleasepool {
        id<MTLDevice> metal = (id<MTLDevice>)(void*)device;
        NSError* error = nil;

        id<MTLLibrary> library = [metal newLibraryWithSource:[NSString stringWithUTF8String:g_present_metal_source] options:nil error:&error];
        if (!library) {
            KERROR("[present] the shaders did not compile: %s", error ? error.localizedDescription.UTF8String : "no reason given");
            return false;
        }

        id<MTLRenderPipelineState> pipeline_pq = PresenterMakePipeline(metal, library, MTLPixelFormatBGR10A2Unorm);
        id<MTLRenderPipelineState> pipeline_sdr = PresenterMakePipeline(metal, library, MTLPixelFormatBGRA8Unorm);
        [library release];
        present->pipeline_pq = (void*)pipeline_pq;
        present->pipeline_sdr = (void*)pipeline_sdr;

        MTLSamplerDescriptor* sampler_descriptor = [[MTLSamplerDescriptor alloc] init];
        sampler_descriptor.minFilter = MTLSamplerMinMagFilterLinear;
        sampler_descriptor.magFilter = MTLSamplerMinMagFilterLinear;
        sampler_descriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
        sampler_descriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
        present->sampler = (void*)[metal newSamplerStateWithDescriptor:sampler_descriptor];
        [sampler_descriptor release];

        CVMetalTextureCacheRef texture_cache = nullptr;
        if (CVMetalTextureCacheCreate(kCFAllocatorDefault, nullptr, metal, nullptr, &texture_cache) != kCVReturnSuccess) {
            texture_cache = nullptr;
        }

        present->texture_cache = (void*)texture_cache;
        if (!pipeline_pq || !pipeline_sdr || !present->sampler || !texture_cache) {
            KERROR("[present] the window's drawing could not be set up");
            VideoPresenterClose(present);

            return false;
        }

        // The layer is made here; the main thread sets it up and puts it in the window on a view of its own
        // Until then the drawing thread finds no drawable in it and lets those frames go
        // The block holds the content view and the layer until it has run
        NSWindow* ns_window = (NSWindow*)glfwGetCocoaWindow(window->PlatformWindowHandle);
        NSView* view = [ns_window.contentView retain];
        CAMetalLayer* layer = [[CAMetalLayer alloc] init];
        [CATransaction flush];
        present->view = (void*)view;
        present->layer = (void*)layer;
        f32 white_nits = options->white_nits;
        f32 peak_nits = options->peak_nits;
        u32 width = (u32)window->FramebufferWidth;
        u32 height = (u32)window->FramebufferHeight;
        dispatch_async(dispatch_get_main_queue(), ^{
            layer.device = metal;
            layer.opaque = YES;
            // Not framebuffer-only, so a frame can be read back when it is written to a file
            layer.framebufferOnly = NO;
            layer.contentsScale = view.window.backingScaleFactor;
            layer.drawableSize = CGSizeMake(width > 0 ? width : 1, height > 0 ? height : 1);
            PresenterSetUpLayer(layer, false, white_nits, peak_nits);
            KraftVideoView* video_view = [[KraftVideoView alloc] initWithFrame:view.bounds metalLayer:layer];
            video_view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            [view addSubview:video_view];
            KINFO("[present] The picture's view is in the window, %.0fx%.0f points, %s its layer", video_view.bounds.size.width,
                  video_view.bounds.size.height, video_view.layer == layer ? "with the Metal layer as" : "WITHOUT the Metal layer as");
            [video_view release];
        });

        present->width = width;
        present->height = height;
        present->layer_set_up = true;
        present->hdr_layer = false;
    }

    return true;
}

void VideoPresenterSetDisplayHdr(VideoPresenter* present, b32 display_hdr) {
    present->options.display_hdr = display_hdr;
}

// CGWindowListCreateImage, looked up when the program runs, as newer SDKs no longer declare it
typedef CGImageRef (*WindowImageFunction)(CGRect, CGWindowListOption, CGWindowID, CGWindowImageOption);

// Writes what the window server shows of the window to `path`, as raw rows of four bytes a pixel
// A program may read its own windows without the permission to record the screen
// Logs a warning and writes nothing when the system gives no picture of the window
static void VideoPresenterDumpWindow(NSWindow* ns_window, const char* path) {
    WindowImageFunction create_image = (WindowImageFunction)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    if (!create_image) {
        KWARN("[present] this macOS has no CGWindowListCreateImage, so what the window shows is not written");
        return;
    }

    CGImageRef image = create_image(CGRectNull, kCGWindowListOptionIncludingWindow, (CGWindowID)ns_window.windowNumber,
                                    kCGWindowImageBoundsIgnoreFraming | kCGWindowImageNominalResolution);
    if (!image) {
        KWARN("[present] the window server gave no picture of the window");
        return;
    }

    u32 width = (u32)CGImageGetWidth(image);
    u32 height = (u32)CGImageGetHeight(image);
    u64 row_bytes = CGImageGetBytesPerRow(image);
    CFDataRef data = CGDataProviderCopyData(CGImageGetDataProvider(image));
    fs::FileHandle file = {};
    if (data && CGImageGetBitsPerPixel(image) == 32 && fs::OpenFile(String8FromCString(path), fs::FILE_OPEN_MODE_WRITE, true, &file)) {
        const u8* bytes = CFDataGetBytePtr(data);
        for (u32 y = 0; y < height; y++) {
            fs::WriteFile(&file, bytes + (u64)y * row_bytes, (u64)width * 4);
        }

        fs::CloseFile(&file);
        KINFO("[present] wrote what the window server shows of the window, %ux%u, bitmap info 0x%X, to %s", width, height,
              (u32)CGImageGetBitmapInfo(image), path);
    } else {
        KWARN("[present] the window's picture could not be written (%u bits a pixel)", (u32)CGImageGetBitsPerPixel(image));
    }

    if (data) {
        CFRelease(data);
    }

    CGImageRelease(image);
}

// Writes the frame read back into `pixels` to `path`, as raw rows of four bytes a pixel: BGRA8, or B10G10R10A2 when `hdr`
static void VideoPresenterDump(id<MTLBuffer> pixels, u32 width, u32 height, b32 hdr, const char* path) {
    fs::FileHandle file = {};
    if (!fs::OpenFile(String8FromCString(path), fs::FILE_OPEN_MODE_WRITE, true, &file)) {
        KERROR("[present] Cannot write %s", path);
        return;
    }

    fs::WriteFile(&file, (const u8*)pixels.contents, (u64)width * height * 4);
    fs::CloseFile(&file);
    KINFO("[present] wrote the first frame the window shows, %ux%u %s, to %s", width, height, hdr ? "B10G10R10A2" : "BGRA8", path);
}

b32 VideoPresenterDraw(VideoPresenter* present, const VideoPicture* picture, b32 stream_hdr, const char* dump_path) {
    u32 window_width = (u32)present->window->FramebufferWidth;
    u32 window_height = (u32)present->window->FramebufferHeight;
    if (window_width == 0 || window_height == 0) {
        return true;
    }

    if ((picture->width & 1) || (picture->height & 1) || (picture->crop_left & 1) || (picture->crop_top & 1)) {
        KERROR("[present] A picture with an odd size or crop, which a two-plane texture cannot hold");
        return false;
    }

    @autoreleasepool {
        id<MTLDevice> metal = (id<MTLDevice>)(void*)present->device;
        id<MTLCommandQueue> queue = (id<MTLCommandQueue>)(void*)present->context;
        CAMetalLayer* layer = (CAMetalLayer*)present->layer;

        f64 now = Platform::GetAbsoluteTime();
        if (now - present->display_asked_at >= 1.0) {
            NSWindow* ns_window = (NSWindow*)glfwGetCocoaWindow(present->window->PlatformWindowHandle);
            NSScreen* screen = ns_window.screen;
            present->display_edr = screen && screen.maximumPotentialExtendedDynamicRangeColorComponentValue > 1.0;
            present->display_asked_at = now;
        }

        b32 wants_hdr = stream_hdr && (present->options.display_hdr || present->display_edr);

        // Changes to the layer go to the main thread and reach the drawables a little later
        // Until then frames are drawn for the drawable as it is, so the pipeline and the tone map follow its pixel format
        if (!present->layer_set_up || present->hdr_layer != wants_hdr) {
            f32 white_nits = present->options.white_nits;
            f32 peak_nits = present->options.peak_nits;
            dispatch_async(dispatch_get_main_queue(), ^{
                PresenterSetUpLayer(layer, wants_hdr, white_nits, peak_nits);
            });
            present->layer_set_up = true;
            present->hdr_layer = wants_hdr;
        }

        if (window_width != present->width || window_height != present->height) {
            NSView* view = (NSView*)present->view;
            dispatch_async(dispatch_get_main_queue(), ^{
                layer.contentsScale = view.window.backingScaleFactor;
                layer.drawableSize = CGSizeMake(window_width, window_height);
            });
            present->width = window_width;
            present->height = window_height;
        }

        // The picture's two planes, read as textures where the decoder left them
        CVPixelBufferRef buffer = (CVPixelBufferRef)picture->pixel_buffer;
        CVMetalTextureCacheRef texture_cache = (CVMetalTextureCacheRef)present->texture_cache;
        u32 luma_width = (u32)CVPixelBufferGetWidthOfPlane(buffer, 0);
        u32 luma_height = (u32)CVPixelBufferGetHeightOfPlane(buffer, 0);
        CVMetalTextureRef luma = nullptr;
        CVMetalTextureRef chroma = nullptr;
        CVReturn made = CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault, texture_cache, buffer, nullptr,
                                                                  picture->ten_bit ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm, luma_width, luma_height, 0, &luma);
        if (made == kCVReturnSuccess) {
            made = CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault, texture_cache, buffer, nullptr,
                                                             picture->ten_bit ? MTLPixelFormatRG16Unorm : MTLPixelFormatRG8Unorm,
                                                             CVPixelBufferGetWidthOfPlane(buffer, 1), CVPixelBufferGetHeightOfPlane(buffer, 1), 1, &chroma);
        }

        if (made != kCVReturnSuccess) {
            KERROR("[present] a %ux%u picture cannot be read as textures: %d", picture->width, picture->height, (int)made);
            if (luma) {
                CFRelease(luma);
            }

            return false;
        }

        // No drawable is free (all are on their way to the screen, or the layer is not in the window yet), so this
        // frame is dropped; the next one will show
        id<CAMetalDrawable> drawable = [layer nextDrawable];
        if (!drawable) {
            CFRelease(luma);
            CFRelease(chroma);
            return true;
        }

        u32 target_width = (u32)drawable.texture.width;
        u32 target_height = (u32)drawable.texture.height;
        b32 drawable_hdr = drawable.texture.pixelFormat == MTLPixelFormatBGR10A2Unorm;

        f32 constants[16] = {};
        constants[0] = picture->ten_bit ? 65535.0f / 64.0f : 255.0f;
        constants[1] = picture->ten_bit ? 64.0f : 16.0f;
        constants[2] = picture->ten_bit ? 876.0f : 219.0f;
        constants[3] = picture->ten_bit ? 512.0f : 128.0f;
        constants[4] = picture->ten_bit ? 896.0f : 224.0f;
        constants[5] = stream_hdr ? 1.0f : 0.0f;
        constants[6] = (stream_hdr && !drawable_hdr) ? 1.0f : 0.0f;
        constants[7] = present->options.white_nits;
        constants[8] = present->options.peak_nits;
        constants[9] = (f32)picture->width / (f32)luma_width;
        constants[10] = (f32)picture->height / (f32)luma_height;
        constants[11] = (f32)picture->crop_left / (f32)luma_width;
        constants[12] = (f32)picture->crop_top / (f32)luma_height;

        // As large as fits the window, keeping its shape; the clear leaves black where it does not reach
        f32 scale_x = (f32)target_width / (f32)picture->width;
        f32 scale_y = (f32)target_height / (f32)picture->height;
        f32 scale = scale_x < scale_y ? scale_x : scale_y;
        MTLViewport viewport = {};
        viewport.width = (f32)picture->width * scale;
        viewport.height = (f32)picture->height * scale;
        viewport.originX = ((f32)target_width - viewport.width) * 0.5f;
        viewport.originY = ((f32)target_height - viewport.height) * 0.5f;
        viewport.zfar = 1.0;

        id<MTLCommandBuffer> command = [queue commandBuffer];
        MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = drawable.texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:pass];
        [encoder setRenderPipelineState:(id<MTLRenderPipelineState>)(drawable_hdr ? present->pipeline_pq : present->pipeline_sdr)];
        [encoder setViewport:viewport];
        [encoder setFragmentTexture:CVMetalTextureGetTexture(luma) atIndex:0];
        [encoder setFragmentTexture:CVMetalTextureGetTexture(chroma) atIndex:1];
        [encoder setFragmentSamplerState:(id<MTLSamplerState>)present->sampler atIndex:0];
        [encoder setFragmentBytes:constants length:sizeof(constants) atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [encoder endEncoding];

        id<MTLBuffer> dump_pixels = nil;
        if (dump_path) {
            dump_pixels = [metal newBufferWithLength:(NSUInteger)target_width * target_height * 4 options:MTLResourceStorageModeShared];
            id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
            [blit copyFromTexture:drawable.texture
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(0, 0, 0)
                          sourceSize:MTLSizeMake(target_width, target_height, 1)
                            toBuffer:dump_pixels
                   destinationOffset:0
              destinationBytesPerRow:(NSUInteger)target_width * 4
            destinationBytesPerImage:(NSUInteger)target_width * target_height * 4];
            [blit endEncoding];
        }

        // The picture and its textures are released once the GPU is done with them
        [command presentDrawable:drawable];
        CVPixelBufferRef held = CVPixelBufferRetain(buffer);
        [command addCompletedHandler:^(id<MTLCommandBuffer>) {
          CFRelease(luma);
          CFRelease(chroma);
          CVPixelBufferRelease(held);
        }];
        [command commit];
        CVMetalTextureCacheFlush(texture_cache, 0);
        [CATransaction flush];

        if (dump_pixels) {
            [command waitUntilCompleted];
            VideoPresenterDump(dump_pixels, target_width, target_height, drawable_hdr, dump_path);
            [dump_pixels release];
            // Also writes what the window server shows, after giving the frame time to get there: a frame drawn is not
            // yet a frame seen
            Platform::SleepMilliseconds(300);
            char window_path[512];
            kraft_snprintf(window_path, sizeof(window_path), "%s.window", dump_path);
            VideoPresenterDumpWindow((NSWindow*)glfwGetCocoaWindow(present->window->PlatformWindowHandle), window_path);
        }
    }

    return true;
}

void VideoPresenterClose(VideoPresenter* present) {
    @autoreleasepool {
        if (present->layer) {
            NSView* view = (NSView*)present->view;
            CAMetalLayer* layer = (CAMetalLayer*)present->layer;
            // Removes the picture's view on the main thread, after the block that put it there
            // The main thread may destroy the window first; the block's hold on the view makes that harmless
            dispatch_async(dispatch_get_main_queue(), ^{
                for (NSView* subview in [[view.subviews copy] autorelease]) {
                    if ([subview isKindOfClass:[KraftVideoView class]] && subview.layer == layer) {
                        [subview removeFromSuperview];
                    }
                }
            });
            [layer release];
            [view release];
        }

        if (present->texture_cache) {
            CFRelease((CVMetalTextureCacheRef)present->texture_cache);
        }
        [(id<MTLSamplerState>)present->sampler release];
        [(id<MTLRenderPipelineState>)present->pipeline_sdr release];
        [(id<MTLRenderPipelineState>)present->pipeline_pq release];
    }

    present->view = nullptr;
    present->layer = nullptr;
    present->texture_cache = nullptr;
    present->sampler = nullptr;
    present->pipeline_sdr = nullptr;
    present->pipeline_pq = nullptr;
    present->window = nullptr;
}

} // namespace kraft
