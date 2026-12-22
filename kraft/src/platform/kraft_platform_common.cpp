#include "kraft_platform.h"

#if defined(KRAFT_GUI_APP)
#include <platform/kraft_window.h>
#endif

#if defined(KRAFT_PLATFORM_WINDOWS)
#define WIN32_LEAN_AND_MEAN
#include "Windows.h"

#include <platform/windows/kraft_win32_types.h>
#elif defined(KRAFT_PLATFORM_MACOS)
#include <platform/macos/kraft_macos_types.h>
#elif defined(KRAFT_PLATFORM_LINUX)
#include <platform/linux/kraft_linux_types.h>
#endif

#include <core/kraft_engine.h>
#include <platform/kraft_filesystem.h>

namespace kraft {

// How every crash report's file name starts, "<app>-crash", before "-<time>.txt"
// <app> is EngineConfig::application_name when Platform::Init is given one, otherwise the executable's name
// InstallCrashHandler fills it in, because working it out allocates memory, which the crash handler must not do
static char g_crash_filename[80];

// Takes <app> from EngineConfig::application_name when there is one; each platform's Platform::Init calls it
static void CrashFilenameFromConfig(EngineConfig* config) {
    if (config && config->application_name.count > 0) {
        kraft_snprintf(g_crash_filename, sizeof(g_crash_filename), "%.*s-crash", (int)config->application_name.count, (const char*)config->application_name.ptr);
    }
}

// Returns g_crash_filename, filling it in from the executable's name first if Platform::Init was given no application name
// The crash handler must not call this, since filling it in allocates memory; it reads g_crash_filename directly
static const char* CrashFilename() {
    if (!g_crash_filename[0]) {
        ArenaAllocator* arena = CreateArenaFor(KRAFT_SIZE_KB(16));
        String8 name = fs::Basename(arena, Platform::ExecutablePath(arena));
        if (StringEndsWith(name, S(".exe"))) {
            name.count -= 4;
        }

        if (name.count == 0) {
            name = S("app");
        }

        kraft_snprintf(g_crash_filename, sizeof(g_crash_filename), "%.*s-crash", (int)name.count, (const char*)name.ptr);
        DestroyArena(arena);
    }

    return g_crash_filename;
}

#if defined(KRAFT_GUI_APP)
Window* Platform::GetWindow() {
    return State->PrimaryWindow;
}
#endif

} // namespace kraft