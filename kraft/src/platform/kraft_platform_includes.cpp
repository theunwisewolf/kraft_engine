#include "kraft_filesystem.cpp"
#include "kraft_platform_common.cpp"
#include "kraft_input.cpp"
#include "kraft_tasks.cpp"

#if KRAFT_GUI_APP
#include "kraft_window.cpp"
#endif

#if defined(KRAFT_PLATFORM_WINDOWS)
#include "windows/kraft_win32.cpp"
#include "windows/kraft_win32_filesystem.cpp"
#include "windows/kraft_win32_threading.cpp"
#include "windows/kraft_win32_process.cpp"
#elif defined(KRAFT_PLATFORM_LINUX)
#include "linux/kraft_linux.cpp"
#include "linux/kraft_linux_filesystem.cpp"
#include "linux/kraft_linux_threading.cpp"
#elif defined(KRAFT_PLATFORM_MACOS)
#include "macos/kraft_macos.mm"
#include "macos/kraft_macos_filesystem.mm"
#include "macos/kraft_macos_threading.cpp"
#include "macos/kraft_macos_process.cpp"
#endif