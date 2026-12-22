#include "kraft_linux.h"

#include <core/kraft_core.h>

#ifdef KRAFT_PLATFORM_LINUX

#if defined(KRAFT_GUI_APP)
#error "kraft has no window code for Linux yet: only programs without a window build there"
#endif

#include <dirent.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <core/kraft_allocators.h>
#include <core/kraft_log.h>
#include <core/kraft_string.h>
#include <core/kraft_strings.h>
#include <core/kraft_thread_context.h>
#include <platform/kraft_platform.h>
#include <platform/linux/kraft_linux_types.h>

// The start of the executable, set by the linker; for a position-independent one, where it was loaded
// Crash reports give addresses as offsets from it
extern "C" char __executable_start;

namespace kraft {

PlatformState* Platform::State = nullptr;

// ANSI Select Graphic Rendition codes: a foreground colour in the low 16 bits, a background colour above them
const int Platform::ConsoleColorBlack = 30;
const int Platform::ConsoleColorLoWhite = 37;
const int Platform::ConsoleColorHiWhite = 97;
const int Platform::ConsoleColorLoRed = 31;
const int Platform::ConsoleColorHiRed = 91;
const int Platform::ConsoleColorLoGreen = 32;
const int Platform::ConsoleColorHiGreen = 92;
const int Platform::ConsoleColorLoBlue = 34;
const int Platform::ConsoleColorHiBlue = 94;
const int Platform::ConsoleColorLoYellow = 33;
const int Platform::ConsoleColorHiYellow = 93;
const int Platform::ConsoleColorLoCyan = 36;
const int Platform::ConsoleColorHiCyan = 96;
const int Platform::ConsoleColorLoMagenta = 35;
const int Platform::ConsoleColorHiMagenta = 95;
const int Platform::ConsoleColorLoGray = 37;
const int Platform::ConsoleColorHiGray = 90;

const int Platform::ConsoleColorBGBlack = 40 << 16;
const int Platform::ConsoleColorBGLoWhite = 47 << 16;
const int Platform::ConsoleColorBGHiWhite = 107 << 16;
const int Platform::ConsoleColorBGLoRed = 41 << 16;
const int Platform::ConsoleColorBGHiRed = 101 << 16;
const int Platform::ConsoleColorBGLoGreen = 42 << 16;
const int Platform::ConsoleColorBGHiGreen = 102 << 16;
const int Platform::ConsoleColorBGLoBlue = 44 << 16;
const int Platform::ConsoleColorBGHiBlue = 104 << 16;
const int Platform::ConsoleColorBGLoYellow = 43 << 16;
const int Platform::ConsoleColorBGHiYellow = 103 << 16;
const int Platform::ConsoleColorBGLoCyan = 46 << 16;
const int Platform::ConsoleColorBGHiCyan = 106 << 16;
const int Platform::ConsoleColorBGLoMagenta = 45 << 16;
const int Platform::ConsoleColorBGHiMagenta = 105 << 16;

static u64 LinuxClockNanoseconds(clockid_t clock) {
    struct timespec now = {};
    clock_gettime(clock, &now);

    return (u64)now.tv_sec * 1000000000ull + (u64)now.tv_nsec;
}

static u64 s_start_nanoseconds;

bool Platform::Init(struct EngineConfig* config) {
    State = (PlatformState*)Malloc(sizeof(PlatformState), false);
    MemZero(State, sizeof(PlatformState));
    CrashFilenameFromConfig(config);
    s_start_nanoseconds = LinuxClockNanoseconds(CLOCK_MONOTONIC_RAW);

    return true;
}

bool Platform::PollEvents() {
    return false;
}

void Platform::Shutdown() {
    Free(State);
}

// ------------------------------------------
// Memory Specific Functions
// ------------------------------------------

void* Platform::MemReserve(u64 size) {
    void* region = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);

    return region == MAP_FAILED ? nullptr : region;
}

bool Platform::MemCommit(void* address, u64 size) {
    return mprotect(address, size, PROT_READ | PROT_WRITE) == 0;
}

// Returns the pages to the system at once; they read as zero when they are committed again
void Platform::MemDecommit(void* address, u64 size) {
    madvise(address, size, MADV_DONTNEED);
    mprotect(address, size, PROT_NONE);
}

void Platform::MemRelease(void* address, u64 size) {
    munmap(address, size);
}

u64 Platform::MemPageSize() {
    return (u64)sysconf(_SC_PAGESIZE);
}

u64 Platform::MemResidentBytes(void* address, u64 size) {
    u64 page_size = MemPageSize();
    u64 end = (u64)address + size;
    unsigned char pages[1024];
    u64 resident = 0;
    for (u64 at = (u64)address & ~(page_size - 1); at < end; at += sizeof(pages) * page_size) {
        u64 length = end - at < sizeof(pages) * page_size ? end - at : sizeof(pages) * page_size;
        if (mincore((void*)at, length, pages) != 0) {
            continue;
        }

        for (u64 index = 0; index < (length + page_size - 1) / page_size; index++) {
            if (pages[index] & 1) {
                resident += page_size;
            }
        }
    }

    return resident;
}

void* Platform::Malloc(u64 size, bool aligned) {
    return malloc(size);
}

void* Platform::Realloc(void* region, u64 size, bool aligned) {
    return realloc(region, size);
}

void Platform::Free(void* region) {
    free(region);
}

void* Platform::MemZero(void* region, u64 size) {
    return memset(region, 0, size);
}

void* Platform::MemCpy(void* dst, const void* src, u64 size) {
    return memcpy(dst, src, size);
}

void* Platform::MemSet(void* region, int value, u64 size) {
    return memset(region, value, size);
}

int Platform::MemCmp(const void* a, const void* b, u64 size) {
    return memcmp(a, b, size);
}

void* Platform::MemMove(void* dst, const void* src, u64 size) {
    return memmove(dst, src, size);
}

const void* Platform::MemChr(const void* region, int value, u64 size) {
    return memchr(region, value, size);
}

// ------------------------------------------
// Console Specific Functions
// ------------------------------------------

static void LinuxConsoleWriteColored(FILE* stream, const char* text, int color) {
    int foreground = color & 0xffff;
    int background = color >> 16;
    fprintf(stream, "\x1B[0;%d;%dm%s\x1B[0m", foreground ? foreground : 39, background ? background : 49, text);
}

void Platform::ConsoleSetColor(int color) {
    int foreground = color & 0xffff;
    int background = color >> 16;
    fprintf(stdout, "\x1B[%d;%dm", foreground ? foreground : 39, background ? background : 49);
}

void Platform::ConsoleOutputString(const char* text) {
    fputs(text, stdout);
}

void Platform::ConsoleOutputString(const char* text, int color) {
    LinuxConsoleWriteColored(stdout, text, color);
}

void Platform::ConsoleOutputStringError(const char* text) {
    fputs(text, stderr);
}

void Platform::ConsoleOutputStringError(const char* text, int color) {
    LinuxConsoleWriteColored(stderr, text, color);
}

void Platform::ConsoleResetFormatting() {
    fputs("\x1B[0m", stdout);
}

bool Platform::RandomBytes(void* out, u64 count) {
    u8* bytes = (u8*)out;
    while (count > 0) {
        ssize_t received = getrandom(bytes, count, 0);
        if (received < 0) {
            if (errno == EINTR) {
                continue;
            }

            return false;
        }

        bytes += received;
        count -= (u64)received;
    }

    return true;
}

// Not available on Linux yet: the system has no ECDSA verifier of its own, and none is vendored
// Every signature fails, with an error logged
bool Platform::VerifyEcdsaP256(const u8* public_key, const u8* digest, const u8* signature) {
    KERROR("[platform] ECDSA P-256 signatures cannot be verified on Linux yet");

    return false;
}

u64 Platform::TimeNowNS() {
    return LinuxClockNanoseconds(CLOCK_REALTIME);
}

f64 Platform::GetClockTimeNS() {
    return (f64)LinuxClockNanoseconds(CLOCK_MONOTONIC_RAW);
}

f64 Platform::GetAbsoluteTime() {
    return (f64)LinuxClockNanoseconds(CLOCK_MONOTONIC_RAW) / 1000000000.0;
}

f64 Platform::GetElapsedTime() {
    return (f64)(LinuxClockNanoseconds(CLOCK_MONOTONIC_RAW) - s_start_nanoseconds) / 1000000.0;
}

void Platform::SleepMilliseconds(u64 milliseconds) {
    struct timespec duration = {(time_t)(milliseconds / 1000), (long)((milliseconds % 1000) * 1000000)};
    while (nanosleep(&duration, &duration) != 0 && errno == EINTR) {}
}

const char* Platform::GetKeyName(Keys key) {
    return "";
}

const char* Platform::GetEnv(const char* key) {
    return getenv(key);
}

// Writes the running program's path, with links followed, into `out`
// Returns its length; 0, with `out` empty, when the system gives none
static u64 LinuxExecutablePath(char* out, u64 capacity) {
    ssize_t length = readlink("/proc/self/exe", out, capacity - 1);
    if (length < 0) {
        length = 0;
    }

    out[length] = 0;

    return (u64)length;
}

String8 Platform::ExecutablePath(ArenaAllocator* arena) {
    char path[PATH_MAX];
    if (LinuxExecutablePath(path, sizeof(path)) == 0) {
        return String8{};
    }

    return StringCopy(arena, String8FromCString(path));
}

String8 Platform::ExecutableDirectory(ArenaAllocator* arena) {
    String8 path = ExecutablePath(arena);
    u64 length = path.count;
    while (length > 0 && path.ptr[length - 1] != '/') {
        length--;
    }

    if (length > 1) {
        length--;
    }

    return StringCopy(arena, String8{{path.ptr}, length});
}

// The number on the line of /proc/self/status that starts with `name`, such as "VmRSS:" (in kB) or "Threads:"
// 0 when there is no such line
static u64 LinuxStatusValue(const char* name) {
    FILE* status = fopen("/proc/self/status", "r");
    if (!status) {
        return 0;
    }

    u64 value = 0;
    u64 name_length = strlen(name);
    char line[256];
    while (fgets(line, sizeof(line), status)) {
        if (strncmp(line, name, name_length) == 0) {
            value = strtoull(line + name_length, nullptr, 10);
            break;
        }
    }
    fclose(status);

    return value;
}

// The process's resident memory (VmRSS), the figure top shows
u64 Platform::ProcessMemoryBytes() {
    return LinuxStatusValue("VmRSS:") * 1024;
}

// Graphics memory cannot be told apart from the rest on Linux yet, so these do nothing
void Platform::ProcessMemoryGraphicsBegin() {}

void Platform::ProcessMemoryGraphicsEnd() {}

// Fills in only the total and the thread count, and returns false: the breakdown by kind is not available on Linux yet
bool Platform::ProcessMemoryBreakdown(ProcessMemoryUse* out) {
    *out = {};
    out->total = ProcessMemoryBytes();
    out->threads = (u32)LinuxStatusValue("Threads:");

    return false;
}

String8 Platform::SystemFontDirectory(ArenaAllocator* arena) {
    return StringCopy(arena, S("/usr/share/fonts"));
}

String8 Platform::DocumentsDirectory(ArenaAllocator* arena) {
    const char* home = getenv("HOME");
    if (!home || !home[0]) {
        return String8{};
    }

    String8 documents = StringFormat(arena, "%s/Documents", home);
    struct stat info = {};
    if (stat((const char*)documents.ptr, &info) == 0 && S_ISDIR(info.st_mode)) {
        return documents;
    }

    return StringCopy(arena, String8FromCString(home));
}

bool Platform::HasStandardOutput() {
    struct stat output = {};
    if (fstat(STDOUT_FILENO, &output) != 0) {
        return false;
    }

    // Standard output going to /dev/null counts as none, as it does for a service started with nowhere to write
    struct stat null_device = {};
    return stat("/dev/null", &null_device) != 0 || output.st_rdev != null_device.st_rdev || output.st_ino != null_device.st_ino;
}

//
// Crash reports
//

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

static char g_crash_directory[PATH_MAX];

void Platform::SetCrashReportDirectory(const char* directory) {
    kraft_snprintf(g_crash_directory, sizeof(g_crash_directory), "%s", directory ? directory : "");
}

// Where crash reports go: "crashes" under the directory SetCrashReportDirectory gave, or next to the executable
static void CrashReportDirectory(char* out, u64 capacity) {
    if (g_crash_directory[0]) {
        kraft_snprintf(out, (int)capacity, "%s/crashes", g_crash_directory);
        return;
    }

    char path[PATH_MAX];
    u64 length = LinuxExecutablePath(path, sizeof(path));
    while (length > 0 && path[length - 1] != '/') {
        length--;
    }

    kraft_snprintf(out, (int)capacity, "%.*scrashes", (int)length, path);
}

u32 Platform::CrashReportCount() {
    char directory[PATH_MAX];
    CrashReportDirectory(directory, sizeof(directory));

    DIR* listing = opendir(directory);
    if (!listing) {
        return 0;
    }

    char prefix[96];
    int prefix_length = kraft_snprintf(prefix, sizeof(prefix), "%s-", CrashFilename());
    u32 count = 0;
    for (struct dirent* entry = readdir(listing); entry; entry = readdir(listing)) {
        u64 length = strlen(entry->d_name);
        if (strncmp(entry->d_name, prefix, (size_t)prefix_length) == 0 && length > 4 && strcmp(entry->d_name + length - 4, ".txt") == 0) {
            count++;
        }
    }
    closedir(listing);

    return count;
}

static int g_crash_file = -1;

// Prints to standard error and to the crash report when one is open, formatting on the stack so nothing is allocated
static void CrashPrint(const char* format, ...) {
    char line[1024];
    va_list args;
    va_start(args, format);
    int length = kraft_vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (length <= 0) {
        return;
    }

    if (length >= (int)sizeof(line)) {
        length = (int)sizeof(line) - 1;
    }

    write(STDERR_FILENO, line, (size_t)length);
    if (g_crash_file >= 0) {
        write(g_crash_file, line, (size_t)length);
    }
}

static const char* CrashSignalName(int signal_number) {
    switch (signal_number) {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS:  return "SIGBUS";
    case SIGILL:  return "SIGILL";
    case SIGFPE:  return "SIGFPE";
    case SIGABRT: return "SIGABRT";
    case SIGTRAP: return "SIGTRAP";
    }

    return "signal";
}

static const int g_crash_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};

// Writes a crash report, then raises the signal again so the process ends as it would have without the handler
static void CrashHandler(int signal_number, siginfo_t* info, void* context) {
    // Restores every crash signal's default action first, so a crash inside this handler, or the signal raised again
    // at the end, ends the process
    for (u32 index = 0; index < KRAFT_C_ARRAY_SIZE(g_crash_signals); index++) {
        signal(g_crash_signals[index], SIG_DFL);
    }

    char directory[PATH_MAX];
    CrashReportDirectory(directory, sizeof(directory));
    mkdir(directory, 0755);

    time_t now_seconds = time(nullptr);
    struct tm now = {};
    localtime_r(&now_seconds, &now);
    char report_path[PATH_MAX];
    kraft_snprintf(
        report_path, sizeof(report_path), "%s/%s-%04d%02d%02d-%02d%02d%02d.txt", directory, g_crash_filename, now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec
    );
    g_crash_file = open(report_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    fprintf(stderr, "\n[crash] writing %s\n", report_path);

    if (g_crash_file >= 0) {
        char header[256];
        int length =
            kraft_snprintf(header, sizeof(header), "%s report %04d-%02d-%02d %02d:%02d:%02d\n", g_crash_filename, now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec);
        write(g_crash_file, header, (size_t)length);
        if (g_crash_context[0]) {
            write(g_crash_file, g_crash_context, strlen(g_crash_context));
            write(g_crash_file, "\n", 1);
        }
    }

    ucontext_t* user_context = (ucontext_t*)context;
#if defined(__aarch64__)
    u64 pc = user_context ? (u64)user_context->uc_mcontext.pc : 0;
    u64 sp = user_context ? (u64)user_context->uc_mcontext.sp : 0;
#else
    u64 pc = user_context ? (u64)user_context->uc_mcontext.gregs[REG_RIP] : 0;
    u64 sp = user_context ? (u64)user_context->uc_mcontext.gregs[REG_RSP] : 0;
#endif
    u64 load_address = (u64)&__executable_start;
    CrashPrint(
        "[crash] %s (%d) at 0x%llX, code %d, address 0x%llX\n",
        CrashSignalName(signal_number),
        signal_number,
        (unsigned long long)pc,
        info ? info->si_code : 0,
        (unsigned long long)(info ? (u64)info->si_addr : 0)
    );

    CrashPrint("[crash] pc offset=0x%llX sp=0x%llX load address=0x%llX\n", (unsigned long long)(pc - load_address), (unsigned long long)sp, (unsigned long long)load_address);

    void* frames[64];
    int frame_count = backtrace(frames, (int)KRAFT_C_ARRAY_SIZE(frames));
    backtrace_symbols_fd(frames, frame_count, STDERR_FILENO);
    if (g_crash_file >= 0) {
        backtrace_symbols_fd(frames, frame_count, g_crash_file);
    }

    // backtrace_symbols_fd cannot name the executable's own functions, so this prints an addr2line command that can
    // It works for a build that kept its symbols; the faulting instruction comes first, and every address is an offset
    // from where the executable was loaded
    char executable[PATH_MAX];
    LinuxExecutablePath(executable, sizeof(executable));
    CrashPrint("\n[crash] to symbolicate: addr2line -f -C -e %s 0x%llX", executable, (unsigned long long)(pc - load_address));
    for (int index = 0; index < frame_count; index++) {
        CrashPrint(" 0x%llX", (unsigned long long)((u64)frames[index] - load_address));
    }
    CrashPrint("\n");

    if (g_crash_file >= 0 && LogHistoryCount() > 0) {
        CrashPrint("\n[crash] last %u log lines:\n", LogHistoryCount());
        for (u32 index = 0; index < LogHistoryCount(); index++) {
            const char* line = LogHistoryLine(index);
            write(g_crash_file, "  ", 2);
            write(g_crash_file, line, strlen(line));
            write(g_crash_file, "\n", 1);
        }
    }

    if (g_crash_file >= 0) {
        close(g_crash_file);
        g_crash_file = -1;
    }

    raise(signal_number);
}

void Platform::InstallCrashHandler() {
    // Fills in g_crash_filename now, because working it out allocates memory, which the crash handler must not do
    CrashFilename();

    // An alternate signal stack for this thread, so a stack overflow can still be reported; ThreadLaunch gives every
    // other thread its own
    static u8 alternate_stack[KRAFT_SIZE_KB(256)];
    stack_t stack = {};
    stack.ss_sp = alternate_stack;
    stack.ss_size = sizeof(alternate_stack);
    sigaltstack(&stack, nullptr);

    // Calls backtrace once now, because its first call loads libgcc, which is not safe inside a signal handler
    void* frames[4];
    backtrace(frames, 4);

    struct sigaction action = {};
    action.sa_sigaction = CrashHandler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (u32 index = 0; index < KRAFT_C_ARRAY_SIZE(g_crash_signals); index++) {
        sigaction(g_crash_signals[index], &action, nullptr);
    }
}

} // namespace kraft

#endif
