#include "kraft_win32.h"

#include <core/kraft_core.h>

#ifdef KRAFT_PLATFORM_WINDOWS

#pragma comment(lib, "kernel32")

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <dbghelp.h>
#include <psapi.h>
#include <bcrypt.h>
#include <memory>
#include <stdio.h>
#pragma comment(lib, "comdlg32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "ole32")
#pragma comment(lib, "dbghelp")
#pragma comment(lib, "bcrypt")
#pragma comment(lib, "advapi32")

#if defined(KRAFT_GUI_APP)
#include <GLFW/glfw3.h>
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#define GLFW_EXPOSE_NATIVE_WGL
#define GLFW_NATIVE_INCLUDE_NONE
#include <GLFW/glfw3native.h>
#include <platform/kraft_window.h>
#endif

#include <core/kraft_allocators.h>
#include <core/kraft_log.h>
#include <core/kraft_string.h>
#include <core/kraft_strings.h>
#include <core/kraft_thread_context.h>
#include <platform/kraft_platform.h>
#include <platform/windows/kraft_win32_types.h>

namespace kraft {

PlatformState* Platform::State = nullptr;

const int Platform::ConsoleColorBlack = 0;
const int Platform::ConsoleColorLoWhite = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
const int Platform::ConsoleColorHiWhite = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
const int Platform::ConsoleColorLoRed = FOREGROUND_RED;
const int Platform::ConsoleColorHiRed = FOREGROUND_RED | FOREGROUND_INTENSITY;
const int Platform::ConsoleColorLoGreen = FOREGROUND_GREEN;
const int Platform::ConsoleColorHiGreen = FOREGROUND_GREEN | FOREGROUND_INTENSITY;
const int Platform::ConsoleColorLoBlue = FOREGROUND_BLUE;
const int Platform::ConsoleColorHiBlue = FOREGROUND_BLUE | FOREGROUND_INTENSITY;
const int Platform::ConsoleColorLoYellow = Platform::ConsoleColorLoRed | Platform::ConsoleColorLoGreen;
const int Platform::ConsoleColorHiYellow = Platform::ConsoleColorHiRed | Platform::ConsoleColorHiGreen;
const int Platform::ConsoleColorLoCyan = Platform::ConsoleColorLoBlue | Platform::ConsoleColorLoGreen;
const int Platform::ConsoleColorHiCyan = Platform::ConsoleColorHiBlue | Platform::ConsoleColorHiGreen;
const int Platform::ConsoleColorLoMagenta = Platform::ConsoleColorLoBlue | Platform::ConsoleColorLoRed;
const int Platform::ConsoleColorHiMagenta = Platform::ConsoleColorHiBlue | Platform::ConsoleColorHiRed;
const int Platform::ConsoleColorLoGray = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
const int Platform::ConsoleColorHiGray = FOREGROUND_INTENSITY;

const int Platform::ConsoleColorBGBlack = 0;
const int Platform::ConsoleColorBGLoWhite = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE;
const int Platform::ConsoleColorBGHiWhite = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE | BACKGROUND_INTENSITY;
const int Platform::ConsoleColorBGLoRed = BACKGROUND_RED;
const int Platform::ConsoleColorBGHiRed = BACKGROUND_RED | BACKGROUND_INTENSITY;
const int Platform::ConsoleColorBGLoGreen = BACKGROUND_GREEN;
const int Platform::ConsoleColorBGHiGreen = BACKGROUND_GREEN | BACKGROUND_INTENSITY;
const int Platform::ConsoleColorBGLoBlue = BACKGROUND_BLUE;
const int Platform::ConsoleColorBGHiBlue = BACKGROUND_BLUE | BACKGROUND_INTENSITY;
const int Platform::ConsoleColorBGLoYellow = Platform::ConsoleColorBGLoRed | Platform::ConsoleColorBGLoGreen;
const int Platform::ConsoleColorBGHiYellow = Platform::ConsoleColorBGHiRed | Platform::ConsoleColorBGHiGreen;
const int Platform::ConsoleColorBGLoCyan = Platform::ConsoleColorBGLoBlue | Platform::ConsoleColorBGLoGreen;
const int Platform::ConsoleColorBGHiCyan = Platform::ConsoleColorBGHiBlue | Platform::ConsoleColorBGHiGreen;
const int Platform::ConsoleColorBGLoMagenta = Platform::ConsoleColorBGLoBlue | Platform::ConsoleColorBGLoRed;
const int Platform::ConsoleColorBGHiMagenta = Platform::ConsoleColorBGHiBlue | Platform::ConsoleColorBGHiRed;

static LARGE_INTEGER s_StartTime;
static LARGE_INTEGER s_ClockFrequency;
static HANDLE s_ConsoleOutputHandle;
static HANDLE s_ConsoleErrorHandle;
static CONSOLE_SCREEN_BUFFER_INFO s_ConsoleOutputScreenBufferInfo = {};
static CONSOLE_SCREEN_BUFFER_INFO s_ConsoleErrorScreenBufferInfo = {};

static void LogLastError() {
    kraft::String ErrorMessage(1024, 0);
    FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, GetLastError(), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), *ErrorMessage, ErrorMessage.Length, NULL);

    Platform::ConsoleOutputString(*ErrorMessage);
}

bool Platform::Init(struct EngineConfig* config) {
    State = (PlatformState*)Malloc(sizeof(PlatformState), false);
    MemZero(State, sizeof(PlatformState));
    CrashFilenameFromConfig(config);

    QueryPerformanceFrequency(&s_ClockFrequency);
    QueryPerformanceCounter(&s_StartTime);

    s_ConsoleOutputHandle = GetStdHandle(STD_OUTPUT_HANDLE);
    s_ConsoleErrorHandle = GetStdHandle(STD_ERROR_HANDLE);

    DWORD ConsoleMode = 0;
    if (!GetConsoleMode(s_ConsoleOutputHandle, &ConsoleMode)) {
        LogLastError();
        return false;
    }

    ConsoleMode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
    if (!SetConsoleMode(s_ConsoleOutputHandle, ConsoleMode)) {
        LogLastError();
        return false;
    }

    ConsoleMode = 0;
    if (!GetConsoleMode(s_ConsoleErrorHandle, &ConsoleMode)) {
        LogLastError();
        return false;
    }

    ConsoleMode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
    if (!SetConsoleMode(s_ConsoleErrorHandle, ConsoleMode)) {
        LogLastError();
        return false;
    }

    GetConsoleScreenBufferInfo(s_ConsoleOutputHandle, &s_ConsoleOutputScreenBufferInfo);
    GetConsoleScreenBufferInfo(s_ConsoleErrorHandle, &s_ConsoleErrorScreenBufferInfo);

    return true;
}

bool Platform::PollEvents() {
#if defined(KRAFT_GUI_APP)
    return State->PrimaryWindow->PollEvents();
#else
    return false;
#endif
}

void Platform::Shutdown() {
#if defined(KRAFT_GUI_APP)
    if (State->PrimaryWindow) {
        DestroyPlatformWindow(State->PrimaryWindow);
    }
#endif

    Free(State);
}

// ------------------------------------------
// Memory Specific Functions
// ------------------------------------------

void* Platform::MemReserve(uint64_t size) {
    return VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_READWRITE);
}

bool Platform::MemCommit(void* address, uint64_t size) {
    return VirtualAlloc(address, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

void Platform::MemDecommit(void* address, uint64_t size) {
    VirtualFree(address, size, MEM_DECOMMIT);
}

void Platform::MemRelease(void* address, uint64_t size) {
    (void)size;
    VirtualFree(address, 0, MEM_RELEASE);
}

u64 Platform::MemResidentBytes(void* address, u64 size) {
    u64 page_size = MemPageSize();
    u64 end = (u64)address + size;
    PSAPI_WORKING_SET_EX_INFORMATION pages[512];
    u64 resident = 0;
    for (u64 at = (u64)address & ~(page_size - 1); at < end;) {
        u32 count = 0;
        for (; count < KRAFT_C_ARRAY_SIZE(pages) && at < end; count++, at += page_size) {
            pages[count] = {};
            pages[count].VirtualAddress = (void*)at;
        }

        if (QueryWorkingSetEx(GetCurrentProcess(), pages, count * sizeof(pages[0]))) {
            for (u32 index = 0; index < count; index++) {
                if (pages[index].VirtualAttributes.Valid) {
                    resident += page_size;
                }
            }
        }
    }

    return resident;
}

uint64_t Platform::MemPageSize() {
    static uint64_t page_size = 0;
    if (page_size == 0) {
        SYSTEM_INFO info = {};
        GetSystemInfo(&info);
        page_size = info.dwPageSize;
    }

    return page_size;
}

void* Platform::Malloc(uint64_t size, bool aligned) {
    return malloc(size);
}

void* Platform::Realloc(void* region, uint64_t size, bool aligned) {
    return realloc(region, size);
}

void Platform::Free(void* region) {
    free(region);
}

void* Platform::MemZero(void* region, uint64_t size) {
    return memset(region, 0, size);
}

void* Platform::MemCpy(void* dst, const void* src, uint64_t size) {
    return memcpy(dst, src, size);
}

void* Platform::MemSet(void* region, int value, uint64_t size) {
    return memset(region, value, size);
}

int Platform::MemCmp(const void* a, const void* b, uint64_t size) {
    return memcmp(a, b, size);
}

void* Platform::MemMove(void* dst, const void* src, uint64_t size) {
    return memmove(dst, src, size);
}

const void* Platform::MemChr(const void* region, int value, uint64_t size) {
    return memchr(region, value, size);
}

// ------------------------------------------
// Console Specific Functions
// ------------------------------------------

void Platform::ConsoleSetColor(int Color) {
    SetConsoleTextAttribute(s_ConsoleOutputHandle, Color);
}

// https://docs.microsoft.com/en-us/windows/console/using-the-high-level-input-and-output-functions
void Platform::ConsoleOutputString(const char* Str) {
#ifdef UNICODE
    int CharacterCount = MultiByteToWideChar(CP_UTF8, 0, Str, -1, NULL, 0);
    if (!CharacterCount) {
        OutputDebugString(L"MultiByteToWideChar failed to get character count");
        return;
    }

    WString WideString(CharacterCount, 0);
    if (!MultiByteToWideChar(CP_UTF8, 0, str, -1, *WideString, CharacterCount)) {
        OutputDebugString(L"MultiByteToWideChar failed");
        return;
    }

    OutputDebugString(*WideString);
    WriteConsole(s_ConsoleOutputHandle, *WideString, (DWORD)WideString.Length, 0, NULL);
#else
    OutputDebugString(Str);
    WriteConsole(s_ConsoleOutputHandle, Str, (DWORD)StringLength(Str), 0, NULL);
#endif
}

void Platform::ConsoleOutputString(const char* Str, int Color) {
    ConsoleSetColor(Color);
    ConsoleOutputString(Str);
    ConsoleResetFormatting();
}

void Platform::ConsoleOutputStringError(const char* Str) {
#ifdef UNICODE
    int CharacterCount = MultiByteToWideChar(CP_UTF8, 0, Str, -1, NULL, 0);
    if (!CharacterCount) {
        OutputDebugString(L"MultiByteToWideChar failed to get character count");
        return;
    }

    WString WideString(CharacterCount, 0);
    if (!MultiByteToWideChar(CP_UTF8, 0, str, -1, *WideString, CharacterCount)) {
        OutputDebugString(L"MultiByteToWideChar failed");
        return;
    }

    OutputDebugString(*WideString);
    WriteConsole(s_ConsoleErrorHandle, *WideString, (DWORD)WideString.Length, 0, NULL);
#else
    OutputDebugString(Str);
    WriteConsole(s_ConsoleErrorHandle, Str, (DWORD)StringLength(Str), 0, NULL);
#endif
}

void Platform::ConsoleOutputStringError(const char* Str, int Color) {
    ConsoleSetColor(Color);
    ConsoleOutputStringError(Str);
    ConsoleResetFormatting();
}

void Platform::ConsoleResetFormatting() {
    SetConsoleTextAttribute(s_ConsoleErrorHandle, s_ConsoleErrorScreenBufferInfo.wAttributes);
}

bool Platform::RandomBytes(void* out, u64 count) {
    u8* bytes = (u8*)out;
    while (count > 0) {
        ULONG chunk = count > 0x40000000ull ? 0x40000000ul : (ULONG)count;
        if (BCryptGenRandom(nullptr, bytes, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
            return false;
        }

        bytes += chunk;
        count -= chunk;
    }

    return true;
}

bool Platform::VerifyEcdsaP256(const u8* public_key, const u8* digest, const u8* signature) {
    u8 key_blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    BCRYPT_ECCKEY_BLOB* key_header = (BCRYPT_ECCKEY_BLOB*)key_blob;
    key_header->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    key_header->cbKey = 32;
    MemCpy(key_blob + sizeof(BCRYPT_ECCKEY_BLOB), public_key, 64);

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    bool valid = false;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, key_blob, sizeof(key_blob), 0) == 0) {
            valid = BCryptVerifySignature(key, nullptr, (PUCHAR)digest, 32, (PUCHAR)signature, 64, 0) == 0;
            BCryptDestroyKey(key);
        }

        BCryptCloseAlgorithmProvider(algorithm, 0);
    }

    return valid;
}

u64 Platform::TimeNowNS() {
    FILETIME ft;
    ULARGE_INTEGER uli;

    GetSystemTimePreciseAsFileTime(&ft);

    // FILETIME counts 100-ns ticks since 1601; this turns it into nanoseconds since 1970
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;

    // 1601 to 1970 is 11644473600 seconds (369 years and 89 leap days), here in 100-ns ticks
    const u64 EPOCH_DIFF = 116444736000000000ULL;
    uli.QuadPart -= EPOCH_DIFF;

    return (u64)(uli.QuadPart * 100);
}

f64 Platform::GetClockTimeNS() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);

    return (f64)(now.QuadPart * 1000000000.0 / s_ClockFrequency.QuadPart);
}

f64 Platform::GetAbsoluteTime() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);

    return (f64)((f64)now.QuadPart / (f64)s_ClockFrequency.QuadPart);
}

f64 Platform::GetElapsedTime() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);

    LARGE_INTEGER elapsed;
    elapsed.QuadPart = now.QuadPart - s_StartTime.QuadPart;

    // Milliseconds, multiplied before dividing so no precision is lost
    elapsed.QuadPart *= 1000;

    return (f64)((f64)elapsed.QuadPart / (f64)s_ClockFrequency.QuadPart);
}

void Platform::SleepMilliseconds(u64 milliseconds) {
    Sleep((DWORD)milliseconds);
}

const char* Platform::GetKeyName(Keys key) {
#if defined(KRAFT_GUI_APP)
    int keycode = (int)key;
    return glfwGetKeyName(keycode, glfwGetKeyScancode(keycode));
#else
    return "";
#endif
}

const char* Platform::GetEnv(const char* key) {
    return getenv(key);
}

String8 Platform::ExecutablePath(ArenaAllocator* arena) {
    WCHAR module_path[4096];
    DWORD length = GetModuleFileNameW(nullptr, module_path, (DWORD)KRAFT_C_ARRAY_SIZE(module_path));
    if (length == 0 || length >= KRAFT_C_ARRAY_SIZE(module_path)) {
        return String8{};
    }

    i32 bytes = WideCharToMultiByte(CP_UTF8, 0, module_path, (i32)length, nullptr, 0, nullptr, nullptr);
    String8 path = ArenaPushString8Empty(arena, (u64)bytes);
    WideCharToMultiByte(CP_UTF8, 0, module_path, (i32)length, (char*)path.ptr, bytes, nullptr, nullptr);

    return path;
}

String8 Platform::ExecutableDirectory(ArenaAllocator* arena) {
    String8 path = ExecutablePath(arena);
    u64 length = path.count;
    while (length > 0 && path.ptr[length - 1] != '\\' && path.ptr[length - 1] != '/') {
        length--;
    }

    if (length > 0) {
        length--;
    }

    return StringCopy(arena, String8{{path.ptr}, length});
}

u32 Platform::PumpWindowMessages(f64 budget_seconds, bool* out_quit) {
    f64 until = GetAbsoluteTime() + budget_seconds;
    u32 handled = 0;
    MSG message = {};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        handled++;
        if (message.message == WM_QUIT) {
            *out_quit = true;
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
        if (GetAbsoluteTime() >= until) {
            break;
        }
    }

    return handled;
}

void Platform::WaitWindowMessage(f64 timeout_seconds) {
    DWORD milliseconds = timeout_seconds < 0.0 ? INFINITE : (DWORD)(timeout_seconds * 1000.0);
    MsgWaitForMultipleObjectsEx(0, nullptr, milliseconds, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

u64 Platform::ProcessMemoryBytes() {
    PROCESS_MEMORY_COUNTERS_EX2 counters = {};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&counters, sizeof(counters))) {
        return counters.PrivateWorkingSetSize;
    }

    PROCESS_MEMORY_COUNTERS basic = {};
    basic.cb = sizeof(basic);
    return GetProcessMemoryInfo(GetCurrentProcess(), &basic, sizeof(basic)) ? basic.WorkingSetSize : 0;
}

// One allocation as ProcessMemoryBreakdown walks the address space: the regions VirtualAlloc made together
struct Win32Allocation {
    u8* base;
    u8* end;

    // The first committed region; null until one is seen, or when it cannot be read
    u8* first_committed;
    DWORD type;
    bool seen_committed;

    // A guard page marks a thread's stack
    bool guarded;

    // Write-combined pages are graphics memory
    bool write_combined;
};

// A heap block too big for a heap segment, kept until every allocation has been seen, as its heap is found by
// following its links
struct Win32BigBlock {
    u64 header;
    u64 forward;
    u64 back;
    u64 bytes;

    // 1 when its heap is a graphics heap, 0 when not, -1 until its heap is known
    i32 graphics;
};

// What ProcessMemoryBreakdown's walk carries from one allocation to the next
struct Win32Walk {
    // The addresses of this process's own resident pages, in order; `next_page` is how far the walk has got
    u64* pages;
    u64 page_count;
    u64 next_page;

    // The allocation that holds every thread's environment block
    u8* thread_blocks;
    HANDLE heaps[256];
    u32 heap_count;

    // Big blocks waiting until their heap is known
    Win32BigBlock* blocks;
    u32 block_count;
    u32 block_capacity;
};

// The process's heaps at ProcessMemoryGraphicsBegin, and those made between it and ProcessMemoryGraphicsEnd
// The app calls the two around making the graphics device and drawing its first frame, so the new heaps count as graphics
static HANDLE g_heaps_before_graphics[256];
static u32 g_heaps_before_graphics_count;
static HANDLE g_graphics_heaps[64];
static u32 g_graphics_heap_count;

void Platform::ProcessMemoryGraphicsBegin() {
    DWORD count = GetProcessHeaps((DWORD)KRAFT_C_ARRAY_SIZE(g_heaps_before_graphics), g_heaps_before_graphics);
    g_heaps_before_graphics_count = count < KRAFT_C_ARRAY_SIZE(g_heaps_before_graphics) ? count : KRAFT_C_ARRAY_SIZE(g_heaps_before_graphics);
}

void Platform::ProcessMemoryGraphicsEnd() {
    HANDLE heaps[256];
    DWORD count = GetProcessHeaps((DWORD)KRAFT_C_ARRAY_SIZE(heaps), heaps);
    count = count < KRAFT_C_ARRAY_SIZE(heaps) ? count : KRAFT_C_ARRAY_SIZE(heaps);
    for (DWORD index = 0; index < count && g_graphics_heap_count < KRAFT_C_ARRAY_SIZE(g_graphics_heaps); index++) {
        bool before = false;
        for (u32 earlier = 0; earlier < g_heaps_before_graphics_count && !before; earlier++) {
            before = g_heaps_before_graphics[earlier] == heaps[index];
        }
        if (!before) {
            g_graphics_heaps[g_graphics_heap_count++] = heaps[index];
        }
    }
}

static bool Win32IsGraphicsHeap(u64 heap) {
    for (u32 index = 0; index < g_graphics_heap_count; index++) {
        if ((u64)g_graphics_heaps[index] == heap) {
            return true;
        }
    }

    return false;
}

static int Win32CompareAddresses(const void* left, const void* right) {
    u64 a = *(const u64*)left;
    u64 b = *(const u64*)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

// Whether a mapped file's path is under DriverStore, where graphics drivers live
static bool Win32IsDriverStore(const wchar_t* path, DWORD length) {
    const wchar_t* folder = L"\\driverstore\\";
    DWORD folder_length = (DWORD)lstrlenW(folder);
    for (DWORD start = 0; start + folder_length <= length; start++) {
        DWORD matched = 0;
        while (matched < folder_length && towlower(path[start + matched]) == folder[matched]) {
            matched++;
        }
        if (matched == folder_length) {
            return true;
        }
    }

    return false;
}

// Whether the allocation is a heap segment, and which heap it belongs to
// Each segment's header holds a signature, 0xFFEEFFEE at 0x10, and its heap at 0x28
static bool Win32IsHeapSegment(Win32Allocation* allocation, u64* out_heap) {
    u8* header = allocation->first_committed;
    if (!header || header != allocation->base || *(u32*)(header + 0x10) != 0xFFEEFFEE) {
        return false;
    }
    *out_heap = *(u64*)(header + 0x28);

    return true;
}

// Whether the allocation is a heap block too big for a segment
// Such a block gets a region of its own, starting a random distance in, headed by links to its heap's other big
// blocks, then how much of it is committed and reserved
static bool Win32IsBigBlock(Win32Allocation* allocation, u64 page_size) {
    u8* header = allocation->first_committed;
    if (!header) {
        return false;
    }

    u64 forward = *(u64*)(header);
    u64 back = *(u64*)(header + 0x8);
    u64 committed = *(u64*)(header + 0x20);
    u64 reserved = *(u64*)(header + 0x28);
    bool linked = forward >= page_size && back >= page_size && forward % 8 == 0 && back % 8 == 0;

    return linked && reserved == (u64)(allocation->end - allocation->base) && committed > 0 && committed <= reserved && committed % page_size == 0;
}

// Adds an allocation's resident pages to the kind of memory it holds; a big block waits in `walk` until its heap is known
static void Win32CountAllocation(Win32Walk* walk, Win32Allocation* allocation, ProcessMemoryUse* out) {
    if (!allocation->base) {
        return;
    }

    while (walk->next_page < walk->page_count && walk->pages[walk->next_page] < (u64)allocation->base) {
        walk->next_page++;
    }

    u64 resident = 0;
    while (walk->next_page < walk->page_count && walk->pages[walk->next_page] < (u64)allocation->end) {
        resident++;
        walk->next_page++;
    }

    if (resident == 0) {
        return;
    }

    u64 page_size = Platform::MemPageSize();
    u64 bytes = resident * page_size;
    u64 heap = 0;
    if (allocation->type == MEM_IMAGE) {
        wchar_t path[MAX_PATH];
        DWORD length = GetMappedFileNameW(GetCurrentProcess(), allocation->base, path, MAX_PATH);
        if (Win32IsDriverStore(path, length)) {
            out->graphics += bytes;
        } else {
            out->libraries += bytes;
        }
    } else if (allocation->type != MEM_PRIVATE) {
        out->allocated += bytes;
    } else if (allocation->guarded || allocation->base == walk->thread_blocks) {
        out->stacks += bytes;
        out->threads += allocation->guarded ? 1 : 0;
    } else if (allocation->write_combined) {
        out->graphics += bytes;
    } else if (Win32IsHeapSegment(allocation, &heap)) {
        if (Win32IsGraphicsHeap(heap)) {
            out->graphics += bytes;
        } else {
            out->heaps += bytes;
        }
    } else if (Win32IsBigBlock(allocation, page_size) && walk->block_count < walk->block_capacity) {
        u8* header = allocation->first_committed;
        walk->blocks[walk->block_count++] = Win32BigBlock{(u64)header, *(u64*)header, *(u64*)(header + 0x8), bytes, -1};
    } else if (Win32IsBigBlock(allocation, page_size)) {
        out->heaps += bytes;
    } else {
        out->allocated += bytes;
    }
}

// Finds each big block's heap and counts the block as graphics or heap memory
// A block's links lead to its heap's list of big blocks, in the heap's first page, or to neighbouring blocks; passes
// repeat while they place a block, and any block still unplaced counts as heap memory
static void Win32CountBigBlocks(Win32Walk* walk, ProcessMemoryUse* out) {
    u64 page_size = Platform::MemPageSize();
    bool changed = true;
    for (u32 pass = 0; pass <= walk->block_count && changed; pass++) {
        changed = false;
        for (u32 index = 0; index < walk->block_count; index++) {
            Win32BigBlock* block = &walk->blocks[index];
            if (block->graphics >= 0) {
                continue;
            }

            u64 links[2] = {block->forward, block->back};
            for (u32 link = 0; link < 2 && block->graphics < 0; link++) {
                for (u32 heap = 0; heap < walk->heap_count && block->graphics < 0; heap++) {
                    u64 start = (u64)walk->heaps[heap];
                    if (links[link] >= start && links[link] < start + page_size) {
                        block->graphics = Win32IsGraphicsHeap(start) ? 1 : 0;
                    }
                }

                for (u32 other = 0; other < walk->block_count && block->graphics < 0; other++) {
                    if (walk->blocks[other].graphics >= 0 && walk->blocks[other].header == links[link]) {
                        block->graphics = walk->blocks[other].graphics;
                    }
                }
            }

            changed = changed || block->graphics >= 0;
        }
    }

    for (u32 index = 0; index < walk->block_count; index++) {
        if (walk->blocks[index].graphics == 1) {
            out->graphics += walk->blocks[index].bytes;
        } else {
            out->heaps += walk->blocks[index].bytes;
        }
    }
}

bool Platform::ProcessMemoryBreakdown(ProcessMemoryUse* out) {
    *out = {};
    out->total = ProcessMemoryBytes();
    TempArena scratch = ScratchBegin(nullptr, 0);

    PSAPI_WORKING_SET_INFORMATION* set = nullptr;
    u64 capacity = 32768;
    for (u32 attempt = 0; attempt < 4; attempt++) {
        ULONG_PTR* buffer = ArenaPushArrayNoZero(scratch.arena, ULONG_PTR, capacity + 1);
        if (QueryWorkingSet(GetCurrentProcess(), buffer, (DWORD)((capacity + 1) * sizeof(ULONG_PTR)))) {
            set = (PSAPI_WORKING_SET_INFORMATION*)buffer;
            break;
        }

        if (GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }

        // Asks again with room for the entries reported, plus a quarter more for pages added in the meantime
        capacity = ((PSAPI_WORKING_SET_INFORMATION*)buffer)->NumberOfEntries + capacity / 4;
    }

    if (!set) {
        ScratchEnd(scratch);
        return false;
    }

    // Keeps only the pages no other process shares, in address order, to match against each allocation
    Win32Walk* walk = ArenaPush(scratch.arena, Win32Walk);
    u64 page_size = MemPageSize();
    walk->pages = ArenaPushArrayNoZero(scratch.arena, u64, set->NumberOfEntries);
    for (ULONG_PTR index = 0; index < set->NumberOfEntries; index++) {
        if (!set->WorkingSetInfo[index].Shared) {
            walk->pages[walk->page_count++] = (u64)set->WorkingSetInfo[index].VirtualPage * page_size;
        }
    }
    qsort(walk->pages, walk->page_count, sizeof(u64), Win32CompareAddresses);
    DWORD heap_count = GetProcessHeaps((DWORD)KRAFT_C_ARRAY_SIZE(walk->heaps), walk->heaps);
    walk->heap_count = heap_count < KRAFT_C_ARRAY_SIZE(walk->heaps) ? heap_count : KRAFT_C_ARRAY_SIZE(walk->heaps);
    walk->block_capacity = 1024;
    walk->blocks = ArenaPushArrayNoZero(scratch.arena, Win32BigBlock, walk->block_capacity);

    // Every thread's environment block sits in one allocation with the process's, which counts as stack memory
    MEMORY_BASIC_INFORMATION region = {};
    if (VirtualQuery(NtCurrentTeb(), &region, sizeof(region))) {
        walk->thread_blocks = (u8*)region.AllocationBase;
    }

    Win32Allocation allocation = {};
    u8* address = nullptr;
    while (VirtualQuery(address, &region, sizeof(region)) == sizeof(region)) {
        if (region.State != MEM_FREE) {
            if ((u8*)region.AllocationBase != allocation.base) {
                Win32CountAllocation(walk, &allocation, out);
                allocation = {};
                allocation.base = (u8*)region.AllocationBase;
                allocation.type = region.Type;
            }

            if (region.State == MEM_COMMIT && !allocation.seen_committed) {
                allocation.seen_committed = true;
                DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE;
                if ((region.Protect & readable) && !(region.Protect & (PAGE_GUARD | PAGE_WRITECOMBINE | PAGE_NOCACHE))) {
                    allocation.first_committed = (u8*)region.BaseAddress;
                }
            }

            allocation.end = (u8*)region.BaseAddress + region.RegionSize;
            allocation.guarded = allocation.guarded || (region.Protect & PAGE_GUARD);
            allocation.write_combined = allocation.write_combined || (region.Protect & PAGE_WRITECOMBINE);
        }

        u8* next = (u8*)region.BaseAddress + region.RegionSize;
        if (next <= address) {
            break;
        }

        address = next;
    }
    Win32CountAllocation(walk, &allocation, out);
    Win32CountBigBlocks(walk, out);

    ScratchEnd(scratch);
    return true;
}

String8 Platform::SystemFontDirectory(ArenaAllocator* arena) {
    char windows_directory[MAX_PATH];
    UINT length = GetWindowsDirectoryA(windows_directory, (UINT)sizeof(windows_directory));
    return StringFormat(arena, "%.*s/Fonts", (int)length, windows_directory);
}

String8 Platform::DocumentsDirectory(ArenaAllocator* arena) {
    WCHAR folder[4096];
    DWORD room = (DWORD)KRAFT_C_ARRAY_SIZE(folder) - 16;
    DWORD length = GetEnvironmentVariableW(L"USERPROFILE", folder, room);
    if (length == 0 || length >= room) {
        return String8{};
    }

    lstrcpyW(folder + length, L"\\Documents");
    DWORD attributes = GetFileAttributesW(folder);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        length = (DWORD)lstrlenW(folder);
    }

    i32 bytes = WideCharToMultiByte(CP_UTF8, 0, folder, (i32)length, nullptr, 0, nullptr, nullptr);
    String8 path = ArenaPushString8Empty(arena, (u64)bytes);
    WideCharToMultiByte(CP_UTF8, 0, folder, (i32)length, (char*)path.ptr, bytes, nullptr, nullptr);

    return path;
}

bool Platform::HasStandardOutput() {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);

    return output != nullptr && output != INVALID_HANDLE_VALUE;
}

#define KRAFT_CRASH_CONTEXT_MAX 2048
static char g_crash_context[KRAFT_CRASH_CONTEXT_MAX];

void Platform::SetCrashContext(const char* text) {
    if (!text) {
        g_crash_context[0] = 0;
        return;
    }

    strncpy(g_crash_context, text, sizeof(g_crash_context) - 1);
    g_crash_context[sizeof(g_crash_context) - 1] = 0;
}

static char g_crash_directory[MAX_PATH];

void Platform::SetCrashReportDirectory(const char* directory) {
    kraft_snprintf(g_crash_directory, sizeof(g_crash_directory), "%s", directory ? directory : "");
}

// Where crash reports go: "crashes" under the directory SetCrashReportDirectory gave, or next to the executable
static void CrashReportDirectory(char* out, u64 capacity) {
    if (g_crash_directory[0]) {
        kraft_snprintf(out, (int)capacity, "%s\\crashes", g_crash_directory);
        return;
    }

    char module_path[MAX_PATH];
    DWORD length = GetModuleFileNameA(nullptr, module_path, (DWORD)sizeof(module_path));
    while (length > 0 && module_path[length - 1] != '\\' && module_path[length - 1] != '/') {
        length--;
    }
    kraft_snprintf(out, (int)capacity, "%.*scrashes", (int)length, module_path);
}

u32 Platform::CrashReportCount() {
    char directory[MAX_PATH];
    CrashReportDirectory(directory, sizeof(directory));

    char pattern[MAX_PATH];
    kraft_snprintf(pattern, sizeof(pattern), "%s\\%s-*.txt", directory, CrashFilename());

    WIN32_FIND_DATAA found = {};
    HANDLE search = FindFirstFileA(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) {
        return 0;
    }

    u32 count = 0;
    do {
        count++;
    } while (FindNextFileA(search, &found));
    FindClose(search);

    return count;
}

static FILE* g_crash_file;

// Prints to standard error and to the crash report when one is open
static void CrashPrint(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);

    if (g_crash_file) {
        va_start(args, format);
        vfprintf(g_crash_file, format, args);
        va_end(args);
    }
}

// The unhandled-exception filter: writes a crash report, then lets the process end
static LONG WINAPI CrashHandler(EXCEPTION_POINTERS* info) {
    {
        char directory[MAX_PATH];
        CrashReportDirectory(directory, sizeof(directory));
        CreateDirectoryA(directory, nullptr);

        SYSTEMTIME now = {};
        GetLocalTime(&now);
        char report_path[MAX_PATH];
        kraft_snprintf(report_path, sizeof(report_path), "%s\\%s-%04u%02u%02u-%02u%02u%02u.txt", directory, g_crash_filename, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
        g_crash_file = fopen(report_path, "wb");
        fprintf(stderr, "\n[crash] writing %s\n", report_path);
        if (g_crash_file) {
            fprintf(g_crash_file, "%s report %04u-%02u-%02u %02u:%02u:%02u\n", g_crash_filename, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
            if (g_crash_context[0]) {
                fprintf(g_crash_file, "%s\n", g_crash_context);
            }
        }
    }

    CrashPrint("[crash] exception 0x%08lX at %p\n", info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress);

    ULONG_PTR stack_low = 0;
    ULONG_PTR stack_high = 0;
    GetCurrentThreadStackLimits(&stack_low, &stack_high);
    u64 module_base = (u64)GetModuleHandleA(nullptr);
    CrashPrint(
        "[crash] rip rva=0x%llX rsp=0x%llX stack=[0x%llX, 0x%llX) used=%llu KB%s\n",
        (unsigned long long)((u64)info->ExceptionRecord->ExceptionAddress - module_base),
        (unsigned long long)info->ContextRecord->Rsp,
        (unsigned long long)stack_low,
        (unsigned long long)stack_high,
        (unsigned long long)((stack_high - info->ContextRecord->Rsp) / 1024),
        info->ContextRecord->Rsp < stack_low ? "  <-- RSP BELOW STACK LIMIT" : ""
    );
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
        CrashPrint("[crash] %s address 0x%llX\n", info->ExceptionRecord->ExceptionInformation[0] ? "write to" : "read from", (unsigned long long)info->ExceptionRecord->ExceptionInformation[1]);
    }

    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);

    CONTEXT context = *info->ContextRecord;
    STACKFRAME64 frame = {};
    frame.AddrPC.Offset = context.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;

    for (u32 depth = 0; depth < 48; depth++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
            break;
        if (frame.AddrPC.Offset == 0)
            break;

        char symbol_buffer[sizeof(SYMBOL_INFO) + 256] = {};
        SYMBOL_INFO* symbol = (SYMBOL_INFO*)symbol_buffer;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 symbol_displacement = 0;
        const char* name = SymFromAddr(process, frame.AddrPC.Offset, &symbol_displacement, symbol) ? symbol->Name : "?";

        IMAGEHLP_LINE64 line = {};
        line.SizeOfStruct = sizeof(line);
        DWORD line_displacement = 0;
        if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_displacement, &line))
            CrashPrint("  %2u: %s  (%s:%lu)\n", depth, name, line.FileName, line.LineNumber);
        else
            CrashPrint("  %2u: %s\n", depth, name);
    }

    if (g_crash_file && LogHistoryCount() > 0) {
        fprintf(g_crash_file, "\n[crash] last %u log lines:\n", LogHistoryCount());
        for (u32 index = 0; index < LogHistoryCount(); index++) {
            fprintf(g_crash_file, "  %s\n", LogHistoryLine(index));
        }
    }

    fflush(stderr);
    if (g_crash_file) {
        fclose(g_crash_file);
        g_crash_file = nullptr;
    }

    return EXCEPTION_EXECUTE_HANDLER;
}

void Platform::InstallCrashHandler() {
    // Fills in g_crash_filename now, because working it out allocates memory, which the crash handler must not do
    CrashFilename();
    SetUnhandledExceptionFilter(CrashHandler);
}

#if defined(KRAFT_GUI_APP)
static const wchar_t* KRAFT_WINDOW_PROPERTY = L"KraftWindow";

// The resize border's thickness at the window's DPI
static int CustomFrameBorderThickness(HWND window_handle) {
    UINT dpi = GetDpiForWindow(window_handle);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// Keeps the system frame (resize borders, snap, shadow, double-click to maximize) but gives the caption area to the
// client, so the app can draw its own title bar; see Window::SetCaptionRegion
static LRESULT CustomFrameHandle(Window* window, WNDPROC original_proc, HWND window_handle, UINT message, WPARAM wparam, LPARAM lparam) {

    switch (message) {
    case WM_NCCALCSIZE: {
        if (!wparam)
            break;

        NCCALCSIZE_PARAMS* params = (NCCALCSIZE_PARAMS*)lparam;
        LONG original_top = params->rgrc[0].top;
        LRESULT result = CallWindowProcW(original_proc, window_handle, message, wparam, lparam);
        params->rgrc[0].top = original_top;
        if (IsZoomed(window_handle)) {
            params->rgrc[0].top += CustomFrameBorderThickness(window_handle);
        }

        return result;
    }

    case WM_NCHITTEST: {
        LRESULT hit = CallWindowProcW(original_proc, window_handle, message, wparam, lparam);
        if (hit != HTCLIENT)
            return hit;

        POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        ScreenToClient(window_handle, &point);

        int border = CustomFrameBorderThickness(window_handle);
        if (!IsZoomed(window_handle) && point.y < border) {
            if (point.x < border) {
                return HTTOPLEFT;
            }

            if (point.x >= window->FramebufferWidth - border) {
                return HTTOPRIGHT;
            }

            return HTTOP;
        }

        if ((f32)point.y < window->CaptionHeight) {
            Vec2f client_point((f32)point.x, (f32)point.y);
            for (u32 exclusion_index = 0; exclusion_index < window->CaptionExclusionCount; exclusion_index++) {
                if (RectContains(window->CaptionExclusions[exclusion_index], client_point)) {
                    return HTCLIENT;
                }
            }

            return HTCAPTION;
        }

        return HTCLIENT;
    }
    }

    return CallWindowProcW(original_proc, window_handle, message, wparam, lparam);
}

static LRESULT CALLBACK CustomFrameWindowProc(HWND window_handle, UINT message, WPARAM wparam, LPARAM lparam) {
    Window* window = (Window*)GetPropW(window_handle, KRAFT_WINDOW_PROPERTY);
    WNDPROC original_proc = window ? window->PlatformWindowState->OriginalWindowProc : nullptr;
    if (!original_proc) {
        return DefWindowProcW(window_handle, message, wparam, lparam);
    }

    f64 started = Platform::GetAbsoluteTime();
    LRESULT result = CustomFrameHandle(window, original_proc, window_handle, message, wparam, lparam);
    f64 took = Platform::GetAbsoluteTime() - started;
    window->MessageCount++;
    window->MessageSeconds += took;
    if (took > window->SlowestMessageSeconds) {
        window->SlowestMessageSeconds = took;
        window->SlowestMessage = message;
    }

    return result;
}

Window* Platform::CreatePlatformWindow(const WindowOptions* Opts) {
    Window* window = (Window*)Malloc(sizeof(Window), false);
    if (window->Init(Opts) != 0) {
        Free(window);
        return nullptr;
    }

    window->PlatformWindowState = (PlatformWindowState*)Malloc(sizeof(PlatformWindowState), false);
    MemSet(window->PlatformWindowState, 0, sizeof(PlatformWindowState));
    window->PlatformWindowState->hWindow = glfwGetWin32Window(window->PlatformWindowHandle);
    window->PlatformWindowState->hInstance = GetModuleHandleW(NULL);
    if (Opts->CustomTitleBar) {
        HWND window_handle = window->PlatformWindowState->hWindow;
        SetPropW(window_handle, KRAFT_WINDOW_PROPERTY, window);
        window->PlatformWindowState->OriginalWindowProc = (WNDPROC)SetWindowLongPtrW(window_handle, GWLP_WNDPROC, (LONG_PTR)CustomFrameWindowProc);
        SetWindowPos(window_handle, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (IsZoomed(window_handle)) {
            WINDOWPLACEMENT placement = {sizeof(placement)};
            GetWindowPlacement(window_handle, &placement);
            RECT frame = {};
            AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongW(window_handle, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(window_handle, GWL_EXSTYLE), GetDpiForWindow(window_handle));
            LONG restored_width = placement.rcNormalPosition.right - placement.rcNormalPosition.left;
            LONG restored_height = (LONG)Opts->Height + frame.bottom;
            MONITORINFO monitor = {sizeof(monitor)};
            MONITORINFO primary = {sizeof(primary)};
            GetMonitorInfoW(MonitorFromWindow(window_handle, MONITOR_DEFAULTTONEAREST), &monitor);
            GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &primary);
            LONG left = monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - restored_width) / 2 - (primary.rcWork.left - primary.rcMonitor.left);
            LONG top = monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - restored_height) / 2 - (primary.rcWork.top - primary.rcMonitor.top);
            placement.rcNormalPosition = {left, top, left + restored_width, top + restored_height};
            SetWindowPlacement(window_handle, &placement);
        } else {
            RECT client_rect;
            RECT window_rect;
            GetClientRect(window_handle, &client_rect);
            GetWindowRect(window_handle, &window_rect);
            int client_height_excess = (client_rect.bottom - client_rect.top) - (int)Opts->Height;
            SetWindowPos(window_handle, nullptr, 0, 0, window_rect.right - window_rect.left, (window_rect.bottom - window_rect.top) - client_height_excess, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        glfwGetWindowSize(window->PlatformWindowHandle, &window->Width, &window->Height);
        glfwGetFramebufferSize(window->PlatformWindowHandle, &window->FramebufferWidth, &window->FramebufferHeight);
    }

    if (!Opts->Focused) {
        SetWindowPos(window->PlatformWindowState->hWindow, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    if (Opts->Primary) {
        State->PrimaryWindow = window;
    }

    return window;
}

void Platform::DestroyPlatformWindow(Window* window) {
    if (State->PrimaryWindow == window) {
        State->PrimaryWindow = nullptr;
    }

    RemovePropW(window->PlatformWindowState->hWindow, KRAFT_WINDOW_PROPERTY);
    window->Destroy();

    Free(window->PlatformWindowState);
    Free(window);
}

static wchar_t* DialogPushWide(ArenaAllocator* arena, const char* text) {
    int wide_length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    wchar_t* wide = ArenaPushArrayNoZero(arena, wchar_t, (u64)wide_length + 1);
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, wide_length);
    wide[wide_length] = 0;

    return wide;
}

static wchar_t* DialogPushFilter(ArenaAllocator* arena, const char* filter) {
    if (!filter || !filter[0])
        return nullptr;

    wchar_t* wide = DialogPushWide(arena, filter);
    for (wchar_t* character = wide; *character; character++) {
        if (*character == L'|')
            *character = 0;
    }

    return wide;
}

static HWND DialogOwnerWindow() {
    if (Platform::State && Platform::State->PrimaryWindow && Platform::State->PrimaryWindow->PlatformWindowState)
        return Platform::State->PrimaryWindow->PlatformWindowState->hWindow;

    return nullptr;
}

// Uses the common item dialog rather than the old SHBrowseForFolder tree: it is the picker the shell uses everywhere
// else, with the places bar, a typed path and a usable size
bool Platform::OpenFolderDialog(ArenaAllocator* arena, const char* title, String8* out_path) {
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool uninitialize = initialized == S_OK || initialized == S_FALSE;

    IFileOpenDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(result)) {
        if (uninitialize) {
            CoUninitialize();
        }

        return false;
    }

    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    if (title) {
        TempArena scratch = ScratchBegin(&arena, 1);
        i32 length = MultiByteToWideChar(CP_UTF8, 0, title, -1, nullptr, 0);
        wchar_t* wide = ArenaPushArray(scratch.arena, wchar_t, length > 0 ? length : 1);
        if (length > 0) {
            MultiByteToWideChar(CP_UTF8, 0, title, -1, wide, length);
            dialog->SetTitle(wide);
        }

        ScratchEnd(scratch);
    }

    bool ok = false;
    if (dialog->Show(DialogOwnerWindow()) == S_OK) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR chosen = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &chosen))) {
                *out_path = String8FromWide(arena, chosen);
                CoTaskMemFree(chosen);
                ok = true;
            }

            item->Release();
        }
    }

    dialog->Release();
    if (uninitialize) {
        CoUninitialize();
    }

    return ok;
}

bool Platform::OpenFileDialog(ArenaAllocator* arena, const char* filter, String8* out_path) {
    TempArena scratch = ScratchBegin(&arena, 1);
    wchar_t path_buffer[2048];
    path_buffer[0] = 0;

    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = DialogOwnerWindow();
    dialog.lpstrFilter = DialogPushFilter(scratch.arena, filter);
    dialog.lpstrFile = path_buffer;
    dialog.nMaxFile = (DWORD)KRAFT_C_ARRAY_SIZE(path_buffer);
    dialog.Flags = OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST;

    bool ok = GetOpenFileNameW(&dialog) != 0;
    if (ok) {
        *out_path = String8FromWide(arena, path_buffer);
    }

    ScratchEnd(scratch);

    return ok;
}

bool Platform::OpenFilesDialog(ArenaAllocator* arena, const char* filter, String8** out_paths, u32* out_count) {
    *out_paths = nullptr;
    *out_count = 0;
    TempArena scratch = ScratchBegin(&arena, 1);
    DWORD capacity = 1 << 16;
    wchar_t* buffer = ArenaPushArray(scratch.arena, wchar_t, capacity);

    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = DialogOwnerWindow();
    dialog.lpstrFilter = DialogPushFilter(scratch.arena, filter);
    dialog.lpstrFile = buffer;
    dialog.nMaxFile = capacity;
    dialog.Flags = OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;

    bool ok = GetOpenFileNameW(&dialog) != 0;
    if (ok) {
        // One file comes back as its path; several as their folder and then each name, each ending in a zero
        wchar_t* first_name = buffer + lstrlenW(buffer) + 1;
        if (*first_name == 0) {
            *out_paths = ArenaPushArray(arena, String8, 1);
            (*out_paths)[0] = String8FromWide(arena, buffer);
            *out_count = 1;
        } else {
            u32 count = 0;
            for (wchar_t* name = first_name; *name; name += lstrlenW(name) + 1) {
                count++;
            }

            *out_paths = ArenaPushArray(arena, String8, count);
            String8 folder = String8FromWide(scratch.arena, buffer);
            for (wchar_t* name = first_name; *name; name += lstrlenW(name) + 1) {
                String8 file = String8FromWide(scratch.arena, name);
                (*out_paths)[(*out_count)++] = StringFormat(arena, "%S\\%S", folder, file);
            }
        }
    }

    ScratchEnd(scratch);
    return ok;
}

bool Platform::SaveFileDialog(ArenaAllocator* arena, const char* filter, const char* default_extension, String8* out_path, String8 suggested_name) {
    TempArena scratch = ScratchBegin(&arena, 1);
    wchar_t path_buffer[2048];
    path_buffer[0] = 0;
    if (suggested_name.count > 0) {
        lstrcpynW(path_buffer, DialogPushWide(scratch.arena, (const char*)ArenaPushString8Copy(scratch.arena, suggested_name).ptr), (int)KRAFT_C_ARRAY_SIZE(path_buffer));
    }

    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = DialogOwnerWindow();
    dialog.lpstrFilter = DialogPushFilter(scratch.arena, filter);
    dialog.lpstrFile = path_buffer;
    dialog.nMaxFile = (DWORD)KRAFT_C_ARRAY_SIZE(path_buffer);
    dialog.lpstrDefExt = default_extension ? DialogPushWide(scratch.arena, default_extension) : nullptr;
    dialog.Flags = OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    bool ok = GetSaveFileNameW(&dialog) != 0;
    if (ok) {
        *out_path = String8FromWide(arena, path_buffer);
    }

    ScratchEnd(scratch);

    return ok;
}

bool Platform::OpenWithSystem(String8 path) {
    // Clears ELECTRON_RUN_AS_NODE, which VS Code's terminals and debugger set
    // An Electron app that inherits it, VS Code included, would run the file as a script instead of opening it
    SetEnvironmentVariableW(L"ELECTRON_RUN_AS_NODE", nullptr);
    TempArena scratch = ScratchBegin(0, 0);
    wchar_t* wide = DialogPushWide(scratch.arena, (const char*)ArenaPushString8Copy(scratch.arena, path).ptr);
    bool opened = (INT_PTR)ShellExecuteW(nullptr, L"open", wide, nullptr, nullptr, SW_SHOWNORMAL) > 32;
    ScratchEnd(scratch);

    return opened;
}

static bool RegistryWriteString(const wchar_t* path, const wchar_t* name, const wchar_t* value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    bool written = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)value, (DWORD)((wcslen(value) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    RegCloseKey(key);

    return written;
}

static bool RegistryHoldsString(const wchar_t* path, const wchar_t* value) {
    wchar_t held[4096];
    DWORD size = sizeof(held);
    if (RegGetValueW(HKEY_CURRENT_USER, path, nullptr, RRF_RT_REG_SZ, nullptr, held, &size) != ERROR_SUCCESS) {
        return false;
    }

    return wcscmp(held, value) == 0;
}

bool Platform::RegisterUrlScheme(const char* scheme, const char* name) {
    TempArena scratch = ScratchBegin(0, 0);
    String8 executable = ExecutablePath(scratch.arena);
    bool registered = executable.count > 0;
    if (registered) {
        wchar_t* key = DialogPushWide(scratch.arena, (const char*)StringFormat(scratch.arena, "Software\\Classes\\%s", scheme).ptr);
        wchar_t* command_key = DialogPushWide(scratch.arena, (const char*)StringFormat(scratch.arena, "Software\\Classes\\%s\\shell\\open\\command", scheme).ptr);
        wchar_t* command = DialogPushWide(scratch.arena, (const char*)StringFormat(scratch.arena, "\"%S\" \"%%1\"", executable).ptr);
        if (!RegistryHoldsString(command_key, command)) {
            wchar_t* icon_key = DialogPushWide(scratch.arena, (const char*)StringFormat(scratch.arena, "Software\\Classes\\%s\\DefaultIcon", scheme).ptr);
            wchar_t* title = DialogPushWide(scratch.arena, (const char*)StringFormat(scratch.arena, "URL:%s", name).ptr);
            wchar_t* icon = DialogPushWide(scratch.arena, (const char*)StringFormat(scratch.arena, "\"%S\",0", executable).ptr);
            registered = RegistryWriteString(key, nullptr, title) && RegistryWriteString(key, L"URL Protocol", L"") && RegistryWriteString(icon_key, nullptr, icon) &&
                         RegistryWriteString(command_key, nullptr, command);
        }
    }
    ScratchEnd(scratch);

    return registered;
}

struct ProcessWindowSearch {
    DWORD process_id;
    HWND window;
};

static BOOL CALLBACK ProcessWindowVisit(HWND window, LPARAM parameter) {
    ProcessWindowSearch* search = (ProcessWindowSearch*)parameter;
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != search->process_id || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) {
        return TRUE;
    }

    search->window = window;

    return FALSE;
}

static HWND ProcessMainWindow(u32 process_id) {
    ProcessWindowSearch search = {(DWORD)process_id, nullptr};
    EnumWindows(ProcessWindowVisit, (LPARAM)&search);

    return search.window;
}

bool Platform::ProcessHasWindow(u32 process_id) {
    return ProcessMainWindow(process_id) != nullptr;
}

bool Platform::BringProcessToFront(u32 process_id) {
    HWND window = ProcessMainWindow(process_id);
    if (!window) {
        return false;
    }

    if (IsIconic(window)) {
        ShowWindow(window, SW_RESTORE);
    }

    return SetForegroundWindow(window) != 0;
}

bool Platform::RevealInFileManager(String8 path) {
    TempArena scratch = ScratchBegin(0, 0);
    String8 argument = StringFormat(scratch.arena, "/select,\"%S\"", path);
    bool opened = (INT_PTR)ShellExecuteW(nullptr, L"open", L"explorer.exe", DialogPushWide(scratch.arena, (const char*)argument.ptr), nullptr, SW_SHOWNORMAL) > 32;
    ScratchEnd(scratch);

    return opened;
}

void Platform::ShowErrorDialog(const char* title, String8 message) {
    TempArena scratch = ScratchBegin(0, 0);
    wchar_t* wide_title = DialogPushWide(scratch.arena, title ? title : "");
    wchar_t* wide_message = DialogPushWide(scratch.arena, (const char*)ArenaPushString8Copy(scratch.arena, message).ptr);
    MessageBoxW(nullptr, wide_message, wide_title, MB_OK | MB_ICONERROR);
    ScratchEnd(scratch);
}

#endif

#endif
}