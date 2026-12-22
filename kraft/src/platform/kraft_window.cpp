#include "kraft_window.h"

#if !defined(KRAFT_NO_VULKAN)
#include <vulkan/vulkan.h>
#endif
#include <GLFW/glfw3.h>

#include <core/kraft_allocators.h>
#include <core/kraft_core.h>
#include <core/kraft_events.h>
#include <core/kraft_log.h>
#include <core/kraft_memory.h>
#include <core/kraft_string.h>
#include <core/kraft_strings.h>
#include <core/kraft_thread_context.h>
#include <platform/kraft_input.h>

#if defined(KRAFT_PLATFORM_MACOS)
#include <platform/macos/kraft_macos.h>
#endif

namespace kraft {

WindowEvent* WindowEventQueue::PushDrop(int path_count, const char** paths) {
    u32 first_path = drop_path_count;
    for (int path_index = 0; path_index < path_count && drop_path_count < KRAFT_MAX_DROP_PATHS; path_index++) {
        u64 length = CStringLength((u8*)paths[path_index]);
        if (drop_path_storage_used + length + 1 > KRAFT_DROP_PATH_STORAGE_SIZE)
            break;

        u8* destination = drop_path_storage + drop_path_storage_used;
        MemCpy(destination, paths[path_index], length);
        destination[length] = 0;
        drop_paths[drop_path_count++] = String8{{destination}, length};
        drop_path_storage_used += (u32)(length + 1);
    }

    WindowEvent* event = Push(WINDOW_EVENT_DROP);
    if (event) {
        event->paths = drop_paths + first_path;
        event->path_count = drop_path_count - first_path;
    }

    return event;
}

// GLFW gives the cursor in the window's coordinates, which on a Mac are points, while kraft measures everything in
// the framebuffer's pixels
static Vec2f WindowToFramebuffer(Window* window, f64 x, f64 y) {
#if defined(KRAFT_PLATFORM_MACOS)
    if (window->Width > 0 && window->Height > 0) {
        x *= (f64)window->FramebufferWidth / (f64)window->Width;
        y *= (f64)window->FramebufferHeight / (f64)window->Height;
    }
#endif

    return Vec2f((f32)x, (f32)y);
}

// How many windows are open: GLFW is let go of with the last of them
static u32 g_window_count;

int Window::Init(const WindowOptions* Opts) {
    MemSet(this, 0, sizeof(Window));
    this->CustomTitleBar = Opts->CustomTitleBar;
    this->Primary = Opts->Primary;
    this->CurrentCursorShape = CURSOR_SHAPE_ARROW;

    if (!glfwInit()) {
        KERROR("glfwInit() failed");
        return KRAFT_ERROR_GLFW_INIT_FAILED;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_MAXIMIZED, Opts->StartMaximized);
    glfwWindowHint(GLFW_FOCUSED, Opts->Focused);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, Opts->Focused);
#if defined(KRAFT_PLATFORM_WINDOWS)
    // CreatePlatformWindow shows one that is not to take the focus itself, behind the other windows
    glfwWindowHint(GLFW_VISIBLE, Opts->Focused);
#endif
    glfwWindowHint(GLFW_SRGB_CAPABLE, true);

    i32 width = (i32)Opts->Width;
    i32 height = (i32)Opts->Height;
#if defined(KRAFT_PLATFORM_MACOS)
    // A Mac sizes windows in points, and the size asked for is in pixels
    if (GLFWmonitor* primary = glfwGetPrimaryMonitor()) {
        f32 scale_x = 1.0f, scale_y = 1.0f;
        glfwGetMonitorContentScale(primary, &scale_x, &scale_y);
        if (scale_x > 0.0f && scale_y > 0.0f) {
            width = (i32)((f32)width / scale_x + 0.5f);
            height = (i32)((f32)height / scale_y + 0.5f);
        }
    }
#endif

    this->PlatformWindowHandle = glfwCreateWindow(width, height, *Opts->Title, NULL, NULL);
    if (!this->PlatformWindowHandle) {
        if (g_window_count == 0) {
            glfwTerminate();
        }

        KERROR("glfwCreateWindow() failed");
        return KRAFT_ERROR_GLFW_CREATE_WINDOW_FAILED;
    }
#if defined(KRAFT_PLATFORM_MACOS)
    if (Opts->CustomTitleBar) {
        MacUseCustomTitleBar(this, width, height);
    }
#endif

    glfwGetWindowSize(this->PlatformWindowHandle, &this->Width, &this->Height);
    glfwGetFramebufferSize(this->PlatformWindowHandle, &this->FramebufferWidth, &this->FramebufferHeight);

    this->DPI = 1.0f;
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    if (monitor) {
        f32 scale_x, scale_y;
        glfwGetMonitorContentScale(monitor, &scale_x, &scale_y);
        this->DPI = scale_x;

        const GLFWvidmode* mode = glfwGetVideoMode(monitor);
        if (mode && mode->refreshRate > 0) {
            this->RefreshRateHz = (f32)mode->refreshRate;
        }

        if (mode && !Opts->StartMaximized) {
            glfwSetWindowPos(this->PlatformWindowHandle, (mode->width - this->Width) / 2, (mode->height - this->Height) / 2);
        }
    }

    glfwSetWindowUserPointer(this->PlatformWindowHandle, this);
    glfwSetWindowSizeCallback(this->PlatformWindowHandle, WindowSizeCallback);
    glfwSetFramebufferSizeCallback(this->PlatformWindowHandle, FramebufferSizeCallback);
    glfwSetWindowMaximizeCallback(this->PlatformWindowHandle, WindowMaximizeCallback);
    glfwSetKeyCallback(this->PlatformWindowHandle, KeyCallback);
    glfwSetCharCallback(this->PlatformWindowHandle, CharCallback);
    glfwSetMouseButtonCallback(this->PlatformWindowHandle, MouseButtonCallback);
    glfwSetScrollCallback(this->PlatformWindowHandle, ScrollCallback);
    glfwSetCursorPosCallback(this->PlatformWindowHandle, CursorPositionCallback);
    glfwSetDropCallback(this->PlatformWindowHandle, DragDropCallback);

    f64 cursor_x, cursor_y;
    glfwGetCursorPos(this->PlatformWindowHandle, &cursor_x, &cursor_y);
    this->Events.Clear();
    this->Events.cursor_position = WindowToFramebuffer(this, cursor_x, cursor_y);
    if (this->Primary) {
        InputSystem::SetMousePosition(this->Events.cursor_position.x, this->Events.cursor_position.y);
    }
    g_window_count++;

    u32 LengthToCopy = StringLengthClamped(*Opts->Title, sizeof(this->Title));
    StringNCopy(this->Title, *Opts->Title, LengthToCopy);

    return 0;
}

void Window::Destroy() {
    for (u32 cursor_index = 0; cursor_index < CURSOR_SHAPE_COUNT; cursor_index++) {
        if (this->Cursors[cursor_index])
            glfwDestroyCursor(this->Cursors[cursor_index]);
    }

    glfwDestroyWindow(this->PlatformWindowHandle);
    g_window_count--;
    if (g_window_count == 0) {
        glfwTerminate();
    }
}

void Window::SetCursorShape(CursorShape shape) {
    if (shape == this->CurrentCursorShape) {
        return;
    }

    this->CurrentCursorShape = shape;
    if (shape == CURSOR_SHAPE_ARROW) {
        glfwSetCursor(this->PlatformWindowHandle, nullptr);
        return;
    }

    u32 cursor_index = (u32)shape - (u32)CURSOR_SHAPE_ARROW;
    if (cursor_index >= CURSOR_SHAPE_COUNT) {
        return;
    }

    if (!this->Cursors[cursor_index]) {
        this->Cursors[cursor_index] = glfwCreateStandardCursor((int)shape);
    }

    glfwSetCursor(this->PlatformWindowHandle, this->Cursors[cursor_index]);
}

// What one frame may spend on window messages before it is drawn; the rest wait for the next frame.
#define KRAFT_MESSAGE_BUDGET_SECONDS 0.004

static void PumpEvents(Window* window) {
#if defined(KRAFT_PLATFORM_WINDOWS)
    bool quit = false;
    // GLFW's own pump takes messages until there are none, so it only runs when none were waiting, for what it does after
    // its loop: letting go of a Shift key the system sent no release for.
    if (Platform::PumpWindowMessages(KRAFT_MESSAGE_BUDGET_SECONDS, &quit) == 0) {
        glfwPollEvents();
    }
    if (quit) {
        glfwSetWindowShouldClose(window->PlatformWindowHandle, GLFW_TRUE);
    }
#else
    glfwPollEvents();
#endif
}

bool Window::PollEvents() {
    this->Events.Clear();
    PumpEvents(this);
    InputSystem::ProcessEvents(&this->Events);

    return !this->ShouldClose();
}

bool Window::WaitEvents() {
    this->Events.Clear();
#if defined(KRAFT_PLATFORM_WINDOWS)
    Platform::WaitWindowMessage(-1.0);
    PumpEvents(this);
#else
    glfwWaitEvents();
#endif
    InputSystem::ProcessEvents(&this->Events);

    return !this->ShouldClose();
}

bool Window::WaitEvents(f64 timeout_seconds) {
    this->Events.Clear();
#if defined(KRAFT_PLATFORM_WINDOWS)
    Platform::WaitWindowMessage(timeout_seconds);
    PumpEvents(this);
#else
    glfwWaitEventsTimeout(timeout_seconds);
#endif
    InputSystem::ProcessEvents(&this->Events);

    return !this->ShouldClose();
}

bool Window::ShouldClose() {
    return glfwWindowShouldClose(this->PlatformWindowHandle) != 0;
}

bool Window::IsMaximized() {
    return glfwGetWindowAttrib(this->PlatformWindowHandle, GLFW_MAXIMIZED) != 0;
}

void Window::SetWindowTitle(const char* title) {
    glfwSetWindowTitle(this->PlatformWindowHandle, title);
}

void Window::Minimize() {
    glfwIconifyWindow(this->PlatformWindowHandle);
}

void Window::Maximize() {
    glfwMaximizeWindow(this->PlatformWindowHandle);
}

void Window::Restore() {
    glfwRestoreWindow(this->PlatformWindowHandle);
}

void Window::Close() {
    glfwSetWindowShouldClose(this->PlatformWindowHandle, 1);
}

void Window::SetIcon(i32 width, i32 height, const u8* rgba_pixels) {
    GLFWimage image;
    image.width = width;
    image.height = height;
    image.pixels = (unsigned char*)rgba_pixels;
    glfwSetWindowIcon(this->PlatformWindowHandle, 1, &image);
}

void Window::SetCaptionRegion(f32 height, const Rect* excluded_rects, u32 excluded_count) {
    this->CaptionHeight = height;
    this->CaptionExclusionCount = excluded_count < KRAFT_MAX_CAPTION_EXCLUSIONS ? excluded_count : KRAFT_MAX_CAPTION_EXCLUSIONS;
    for (u32 exclusion_index = 0; exclusion_index < this->CaptionExclusionCount; exclusion_index++) {
        this->CaptionExclusions[exclusion_index] = excluded_rects[exclusion_index];
    }
}

#if !defined(KRAFT_PLATFORM_MACOS)
// The app draws the window's buttons itself
f32 Window::SystemCaptionHeight() {
    return 0.0f;
}

Rect Window::SystemCaptionButtons() {
    return RectMinMax(0.0f, 0.0f, 0.0f, 0.0f);
}
#endif

void Window::SetCursorMode(CursorMode Mode) {
    glfwSetInputMode(this->PlatformWindowHandle, GLFW_CURSOR, (int)Mode);
}

CursorMode Window::GetCursorMode() {
    return CursorMode(glfwGetInputMode(this->PlatformWindowHandle, GLFW_CURSOR));
}

void Window::SetCursorPosition(f64 X, f64 Y) {
#if defined(KRAFT_PLATFORM_MACOS)
    if (this->FramebufferWidth > 0 && this->FramebufferHeight > 0) {
        X *= (f64)this->Width / (f64)this->FramebufferWidth;
        Y *= (f64)this->Height / (f64)this->FramebufferHeight;
    }
#endif

    glfwSetCursorPos(this->PlatformWindowHandle, (double)X, (double)Y);
}

void Window::GetCursorPosition(f64* X, f64* Y) {
    glfwGetCursorPos(this->PlatformWindowHandle, X, Y);
#if defined(KRAFT_PLATFORM_MACOS)
    if (this->Width > 0 && this->Height > 0) {
        *X *= (f64)this->FramebufferWidth / (f64)this->Width;
        *Y *= (f64)this->FramebufferHeight / (f64)this->Height;
    }
#endif
}

String8 Window::ClipboardGet(ArenaAllocator* arena) {
    const char* text = glfwGetClipboardString(this->PlatformWindowHandle);
    if (!text)
        return String8{};

    return StringCopy(arena, String8FromCString(text));
}

void Window::ClipboardSet(String8 text) {
    TempArena scratch = ScratchBegin(0, 0);
    char* terminated = ArenaPushString(scratch.arena, text.str, text.count);
    glfwSetClipboardString(this->PlatformWindowHandle, terminated);
    ScratchEnd(scratch);
}

#if !defined(KRAFT_NO_VULKAN)
i32 Window::CreateVulkanSurface(VkInstance_T* instance, VkSurfaceKHR_T** out_surface) {
    return (i32)glfwCreateWindowSurface((VkInstance)instance, this->PlatformWindowHandle, nullptr, (VkSurfaceKHR*)out_surface);
}

const char** Window::RequiredVulkanExtensions(u32* count) {
    return glfwGetRequiredInstanceExtensions(count);
}
#endif

void Window::WindowSizeCallback(GLFWwindow* window, int width, int height) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->Width = width;
    self->Height = height;

    WindowEvent* event = self->Events.Push(WINDOW_EVENT_RESIZE);
    if (event) {
        event->width = width;
        event->height = height;
    }

    EventDataResize data;
    data.width = width;
    data.height = height;
    data.maximized = false;
    EventSystem::Dispatch(EventType::EVENT_TYPE_WINDOW_RESIZE, *(EventData*)(&data), self);
}

void Window::FramebufferSizeCallback(GLFWwindow* window, int width, int height) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->FramebufferWidth = width;
    self->FramebufferHeight = height;
    self->FramebufferResized = true;

    WindowEvent* event = self->Events.Push(WINDOW_EVENT_FRAMEBUFFER_RESIZE);
    if (event) {
        event->width = width;
        event->height = height;
    }
}

void Window::WindowMaximizeCallback(GLFWwindow* window, int maximized) {
    int width, height;
    glfwGetWindowSize(window, &width, &height);

    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->Width = width;
    self->Height = height;

    WindowEvent* event = self->Events.Push(WINDOW_EVENT_MAXIMIZE);
    if (event) {
        event->width = width;
        event->height = height;
        event->maximized = maximized != 0;
    }

    EventDataResize data;
    data.width = width;
    data.height = height;
    data.maximized = maximized != 0;
    EventSystem::Dispatch(EventType::EVENT_TYPE_WINDOW_MAXIMIZE, *(EventData*)(&data), self);
}

void Window::KeyCallback(GLFWwindow* window, int keycode, int scancode, int action, int mods) {
    if (keycode == GLFW_KEY_UNKNOWN)
        return;

    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->Events.modifiers = (u32)mods;

    WindowEvent* event = self->Events.Push(action != GLFW_RELEASE ? WINDOW_EVENT_KEY_PRESS : WINDOW_EVENT_KEY_RELEASE);
    if (event) {
        event->key = (Keys)keycode;
        event->repeat = action == GLFW_REPEAT;
    }
}

void Window::CharCallback(GLFWwindow* window, unsigned int codepoint) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    WindowEvent* event = self->Events.Push(WINDOW_EVENT_TEXT);
    if (event)
        event->codepoint = codepoint;
}

void Window::MouseButtonCallback(GLFWwindow* window, int button, int action, int mods) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->Events.modifiers = (u32)mods;

    WindowEvent* event = self->Events.Push(action == GLFW_PRESS ? WINDOW_EVENT_MOUSE_PRESS : WINDOW_EVENT_MOUSE_RELEASE);
    if (event)
        event->button = (MouseButtons)button;
}

void Window::ScrollCallback(GLFWwindow* window, double xoffset, double yoffset) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    WindowEvent* event = self->Events.Push(WINDOW_EVENT_SCROLL);
    if (!event) {
        return;
    }

    event->scroll = Vec2f((f32)xoffset, (f32)yoffset);
#if defined(KRAFT_PLATFORM_MACOS)
    // A trackpad's deltas are in points, of which GLFW gives a tenth
    if (MacScrollIsPrecise()) {
        event->precise = true;
        event->scroll = Vec2f((f32)xoffset * 10.0f, (f32)yoffset * 10.0f);
    }
#endif
}

void Window::CursorPositionCallback(GLFWwindow* window, double x, double y) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->Events.cursor_position = WindowToFramebuffer(self, x, y);
    self->Events.Push(WINDOW_EVENT_MOUSE_MOVE);
}

void Window::DragDropCallback(GLFWwindow* window, int count, const char** paths) {
    Window* self = (Window*)glfwGetWindowUserPointer(window);
    self->Events.PushDrop(count, paths);

    EventData data;
    data.Int64Value[0] = count;
    data.Int64Value[1] = (i64)paths;
    EventSystem::Dispatch(EventType::EVENT_TYPE_WINDOW_DRAG_DROP, data, self);
}

} // namespace kraft
