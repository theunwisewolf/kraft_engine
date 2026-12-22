#include "kraft_hevc.cpp"

#if defined(KRAFT_PLATFORM_WINDOWS)
#include "windows/kraft_win32_screen_capture.cpp"
#include "windows/kraft_win32_video_convert.cpp"
#include "windows/kraft_win32_nvenc.cpp"
#include "windows/kraft_win32_video_decode.cpp"
#include "windows/kraft_win32_video_present.cpp"
#include "windows/kraft_win32_audio_capture.cpp"
#elif defined(KRAFT_PLATFORM_MACOS)
#include "macos/kraft_macos_media.mm"
#include "macos/kraft_macos_screen_capture.mm"
#include "macos/kraft_macos_test_motion.mm"
#include "macos/kraft_macos_vtenc.mm"
#include "macos/kraft_macos_video_decode.mm"
#include "macos/kraft_macos_video_present.mm"
#include "macos/kraft_macos_audio_capture.mm"
#endif
