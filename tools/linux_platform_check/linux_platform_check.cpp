// Tests kraft's Linux platform layer on its own: threads, locks, files, the directory watch, the trash, time, memory
// and crash reports
// build.sh builds it as one unity build, the way apps on kraft are built; it prints pass or FAIL for each check and
// exits with 1 when any fails
// It works under $HOME/kraft-linux-check and removes what it made; that folder must be on a native Linux file system,
// as inotify reports nothing on a mounted Windows drive under WSL
#include <core/kraft_core_includes.h>
#include <platform/kraft_platform.h>
#include <platform/kraft_filesystem.h>
#include <platform/kraft_threading.h>
#include <core/kraft_events.h>

#include <core/kraft_core_includes.cpp>
#include <containers/kraft_containers_includes.h>
#include <containers/kraft_containers_includes.cpp>
#include <core/kraft_events.cpp>
#include <platform/kraft_platform_includes.cpp>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace kraft;

static int g_failed;

static void Check(const char* what, bool passed) {
    printf("%s: %s\n", passed ? "pass" : "FAIL", what);
    fflush(stdout);
    g_failed += passed ? 0 : 1;
}

struct Shared {
    Mutex lock;
    i64 counter;
    volatile i64 atomic;
    Semaphore semaphore;
    volatile i32 woken;
};

static KRAFT_THREAD_ENTRY(Counter) {
    Shared* shared = (Shared*)user_data;
    for (u32 index = 0; index < 200000; index++) {
        MutexLock(&shared->lock);
        shared->counter++;
        MutexUnlock(&shared->lock);
        AtomicIncrement64(&shared->atomic);
    }
}

static KRAFT_THREAD_ENTRY(Waiter) {
    Shared* shared = (Shared*)user_data;
    if (SemaphoreTake(shared->semaphore, 5000)) {
        AtomicStore32(&shared->woken, 1);
    }
}

// Holds the lock for 100 ms before setting `counter` to 7, so main has to wait for the lock
static KRAFT_THREAD_ENTRY(Sleeper) {
    Shared* shared = (Shared*)user_data;
    MutexLock(&shared->lock);
    Platform::SleepMilliseconds(100);
    shared->counter = 7;
    MutexUnlock(&shared->lock);
}

static void WriteText(String8 path, const char* text) {
    fs::FileHandle file = {};
    if (fs::OpenFile(path, fs::FILE_OPEN_MODE_WRITE, true, &file)) {
        fs::WriteFile(&file, (const u8*)text, strlen(text));
        fs::CloseFile(&file);
    }
}

// Whether the watch reports `wanted` within two seconds, taking everything it reports meanwhile
// With `out_lost`, the watch being lost counts too, and sets it
static bool WatchReports(fs::DirectoryWatch* watch, ArenaAllocator* arena, const char* wanted, bool* out_lost = nullptr) {
    for (u32 waited = 0; waited < 100; waited++) {
        f64 last = 0.0, first = 0.0;
        if (fs::DirectoryWatchHasChanges(watch, &last, &first)) {
            fs::DirectoryWatchChanges changes = fs::DirectoryWatchTakeChanges(watch, arena);
            if (out_lost && changes.lost) {
                *out_lost = true;
                return true;
            }
            for (u32 index = 0; index < changes.path_count; index++) {
                if (wanted && StringEqual(changes.paths[index], String8FromCString(wanted))) {
                    return true;
                }
            }
        }
        Platform::SleepMilliseconds(20);
    }
    return false;
}

static volatile i32 g_wakes;
static void Wake() {
    AtomicIncrement32(&g_wakes);
}

static bool IgnoreTemporary(String8 relative_path) {
    return StringEndsWith(relative_path, S(".tmp"));
}

int main(int argc, char** argv) {
    SetCurrentThreadContext(CreateThreadContext());
    Platform::Init(nullptr);
    g_logger_instance.Init();
    ArenaAllocator* arena = ArenaAlloc();

    // ---- threads, locks, semaphores
    Shared shared = {};
    MutexCreate(&shared.lock);
    Thread threads[8];
    for (u32 index = 0; index < 8; index++) {
        threads[index] = ThreadLaunch(Counter, &shared, S("counter"));
    }
    for (u32 index = 0; index < 8; index++) {
        ThreadJoin(threads[index]);
    }
    Check("eight threads adding under a lock lose no addition", shared.counter == 1600000 && AtomicLoad64(&shared.atomic) == 1600000);

    Mutex zeroed = {};
    MutexLock(&zeroed);
    MutexUnlock(&zeroed);
    Check("a lock that was only zeroed can be taken and let go", zeroed.value == nullptr);

    shared.counter = 0;
    Thread sleeper = ThreadLaunch(Sleeper, &shared, S("sleeper"));
    Platform::SleepMilliseconds(30);
    f64 before_lock = Platform::GetAbsoluteTime();
    MutexLock(&shared.lock);
    f64 waited_for_lock = Platform::GetAbsoluteTime() - before_lock;
    i64 seen = shared.counter;
    MutexUnlock(&shared.lock);
    ThreadJoin(sleeper);
    Check("a lock held by another thread is waited for, without spinning the wait away", seen == 7 && waited_for_lock > 0.04 && waited_for_lock < 0.5);

    shared.semaphore = SemaphoreCreate(0, 16);
    f64 before_take = Platform::GetAbsoluteTime();
    b32 taken = SemaphoreTake(shared.semaphore, 100);
    f64 took = Platform::GetAbsoluteTime() - before_take;
    Check("taking an empty semaphore gives up when its time is over", !taken && took > 0.09 && took < 0.4);
    Thread waiter = ThreadLaunch(Waiter, &shared, S("waiter"));
    Platform::SleepMilliseconds(50);
    SemaphoreDrop(shared.semaphore, 1);
    ThreadJoin(waiter);
    Check("a thread waiting on a semaphore is woken by a drop", AtomicLoad32(&shared.woken) == 1);
    SemaphoreDrop(shared.semaphore, 3);
    Check("three drops can be taken three times and not a fourth", SemaphoreTake(shared.semaphore, 0) && SemaphoreTake(shared.semaphore, 0) && SemaphoreTake(shared.semaphore, 0) && !SemaphoreTake(shared.semaphore, 0));
    SemaphoreDestroy(shared.semaphore);
    Check("a thread's id is the one it was launched with, and there are cores", threads[0].id != 0 && ThreadCurrentId() != threads[0].id && LogicalCoreCount() >= 1);

    // ---- time, memory, the program itself
    f64 time_before = Platform::GetAbsoluteTime();
    Platform::SleepMilliseconds(50);
    f64 slept = Platform::GetAbsoluteTime() - time_before;
    Check("fifty milliseconds of sleep take fifty milliseconds of the clock", slept > 0.049 && slept < 0.2);
    i64 off = (i64)(Platform::TimeNowNS() / 1000000000ull) - (i64)time(nullptr);
    Check("the time of day is the system's", off >= -1 && off <= 1);
    u64 page = Platform::MemPageSize();
    u8* region = (u8*)Platform::MemReserve(page * 64);
    bool committed = region && Platform::MemCommit(region, page * 16);
    for (u32 index = 0; committed && index < 16; index++) {
        region[index * page] = 1;
    }
    u64 resident = committed ? Platform::MemResidentBytes(region, page * 64) : 0;
    Check("sixteen pages written to are sixteen pages resident, of sixty-four reserved", resident == page * 16);
    Platform::MemDecommit(region, page * 16);
    Check("decommitted pages are no longer resident", Platform::MemResidentBytes(region, page * 64) == 0);
    Platform::MemRelease(region, page * 64);
    String8 executable = Platform::ExecutablePath(arena);
    Check("the program knows its own path and folder", StringEndsWith(executable, S("/linux_platform_check")) && fs::DirectoryExists(Platform::ExecutableDirectory(arena)));
    u8 random_a[32], random_b[32];
    Check("random bytes come, and differ", Platform::RandomBytes(random_a, 32) && Platform::RandomBytes(random_b, 32) && memcmp(random_a, random_b, 32) != 0);
    Check("the process's memory and standard output are found", Platform::ProcessMemoryBytes() > 1024 * 1024 && Platform::HasStandardOutput());

    // ---- files
    String8 root = StringFormat(arena, "%s/kraft-linux-check/work-%d", getenv("HOME"), (int)getpid());
    String8 deep = StringFormat(arena, "%S/a/b/c", root);
    Check("nested folders are made", fs::MakeDirectories(arena, deep) && fs::DirectoryExists(deep) && !fs::FileExists(deep));
    String8 file = StringFormat(arena, "%S/a/file.txt", root);
    WriteText(file, "hello kraft");
    u64 size = 0;
    String8 contents = {};
    Check("a file written is there, with its size and its contents",
          fs::FileExists(file) && fs::FileSize(file, &size) && size == 11 && fs::ReadEntireFile(arena, file, &contents) == fs::FILE_READ_STATUS_OK && StringEqual(contents, S("hello kraft")));
    Check("a file that is not there reads as missing", fs::ReadEntireFile(arena, StringFormat(arena, "%S/none", root), &contents) == fs::FILE_READ_STATUS_MISSING);
    String8 other = StringFormat(arena, "%S/a/other.txt", root);
    WriteText(other, "other");
    Check("a move onto something that is there is refused unless replacing is asked for", !fs::MovePath(file, other, false) && fs::FileExists(file) && fs::MovePath(file, other, true) && !fs::FileExists(file));
    Check("a move to a free name goes through", fs::MovePath(other, file, false) && fs::FileExists(file));

    String8 listed = StringFormat(arena, "%S/listed", root);
    fs::MakeDirectories(arena, StringFormat(arena, "%S/B", listed));
    WriteText(StringFormat(arena, "%S/ab", listed), "12");
    WriteText(StringFormat(arena, "%S/a_b", listed), "123");
    WriteText(StringFormat(arena, "%S/a", listed), "1");
    fs::LinkInfo link = {};
    link.target = S("ab");
    Check("a link is made and read back", fs::MakeLink(StringFormat(arena, "%S/z-link", listed), &link) && fs::IsLink(StringFormat(arena, "%S/z-link", listed)) && !fs::IsLink(StringFormat(arena, "%S/ab", listed)));
    fs::LinkInfo read_link = {};
    fs::FileIdentity identity_a = {}, identity_b = {};
    Check("the link says where it points, and is the same file as what it points to",
          fs::ReadLink(arena, StringFormat(arena, "%S/z-link", listed), &read_link) && StringEqual(read_link.target, S("ab")) && !read_link.directory &&
              fs::GetFileIdentity(StringFormat(arena, "%S/z-link", listed), &identity_a) && fs::GetFileIdentity(StringFormat(arena, "%S/ab", listed), &identity_b) &&
              identity_a.index == identity_b.index && identity_a.volume == identity_b.volume);
    fs::Directory directory = fs::ReadDirEntries(arena, listed);
    bool ordered = directory.entry_count == 5 && StringEqual(directory.entries[0].name, S("a")) && StringEqual(directory.entries[1].name, S("ab")) &&
                   StringEqual(directory.entries[2].name, S("a_b")) && StringEqual(directory.entries[3].name, S("B")) && StringEqual(directory.entries[4].name, S("z-link"));
    Check("a folder is listed by name with case folded, \"a_b\" after \"ab\"", ordered);
    Check("the listing knows folders, links and sizes",
          ordered && directory.entries[3].is_directory && !directory.entries[0].is_directory && directory.entries[2].file_size == 3 && directory.entries[4].is_link &&
              directory.entries[4].file_size == 2 && directory.entries[1].modified_time > 1700000000);
    Check("files are counted without the folder among them", fs::GetFileCount(listed) == 4 && fs::ReadDir(arena, listed).entry_count == 4);
    Check("a link is removed and what it pointed to stays", fs::RemoveLink(StringFormat(arena, "%S/z-link", listed)) && fs::FileExists(StringFormat(arena, "%S/ab", listed)));
    Check("a file is removed, and a folder only once it is empty",
          !fs::RemoveEmptyDirectory(StringFormat(arena, "%S/a", root)) && fs::RemoveFile(file) && !fs::FileExists(file) && fs::RemoveEmptyDirectory(deep) && !fs::DirectoryExists(deep));

    // ---- the trash, kept out of the real one
    String8 data_home = StringFormat(arena, "%S/data-home", root);
    setenv("XDG_DATA_HOME", (const char*)data_home.ptr, 1);
    String8 doomed = StringFormat(arena, "%S/doomed file.txt", root);
    WriteText(doomed, "doomed");
    bool trashed = fs::MoveToTrash(doomed);
    String8 note = {};
    fs::ReadEntireFile(arena, StringFormat(arena, "%S/Trash/info/doomed file.txt.trashinfo", data_home), &note);
    Check("a file moved to the trash is in it, with a note of where it was",
          trashed && !fs::FileExists(doomed) && fs::FileExists(StringFormat(arena, "%S/Trash/files/doomed file.txt", data_home)) && StringStartsWith(note, S("[Trash Info]\nPath=/")) &&
              strstr((const char*)note.ptr, "doomed%20file.txt\nDeletionDate=20") != nullptr);
    WriteText(doomed, "doomed again");
    Check("a second file of the same name gets a name of its own there", fs::MoveToTrash(doomed) && fs::FileExists(StringFormat(arena, "%S/Trash/files/doomed file.txt.2", data_home)));

    // ---- the folder watch
    String8 watched = StringFormat(arena, "%S/watched", root);
    fs::MakeDirectories(arena, StringFormat(arena, "%S/sub", watched));
    fs::DirectoryWatch* flat = fs::DirectoryWatchStart(watched, false, IgnoreTemporary, Wake);
    Check("a folder can be watched", flat != nullptr);
    if (flat) {
        WriteText(StringFormat(arena, "%S/new.txt", watched), "1");
        Check("a file made in a watched folder is reported, and the waiter woken", WatchReports(flat, arena, "new.txt") && AtomicLoad32(&g_wakes) > 0);
        WriteText(StringFormat(arena, "%S/skip.tmp", watched), "1");
        WriteText(StringFormat(arena, "%S/sub/below.txt", watched), "1");
        WriteText(StringFormat(arena, "%S/after.txt", watched), "1");
        f64 last = 0.0, first = 0.0;
        bool seen_after = false, seen_wrong = false;
        for (u32 waited = 0; waited < 50 && !seen_after; waited++) {
            if (fs::DirectoryWatchHasChanges(flat, &last, &first)) {
                fs::DirectoryWatchChanges changes = fs::DirectoryWatchTakeChanges(flat, arena);
                for (u32 index = 0; index < changes.path_count; index++) {
                    seen_after = seen_after || StringEqual(changes.paths[index], S("after.txt"));
                    seen_wrong = seen_wrong || StringEqual(changes.paths[index], S("skip.tmp")) || StringEqual(changes.paths[index], S("sub/below.txt"));
                }
            }
            Platform::SleepMilliseconds(20);
        }
        Check("what the filter leaves out and what is in a folder below are not reported by a watch of one folder", seen_after && !seen_wrong);
        fs::DirectoryWatchStop(flat);
    }

    fs::DirectoryWatch* deep_watch = fs::DirectoryWatchStart(watched, true, nullptr, nullptr);
    Check("a folder and all below it can be watched", deep_watch != nullptr);
    if (deep_watch) {
        WriteText(StringFormat(arena, "%S/sub/below.txt", watched), "2");
        Check("a change in a folder below is reported with its path", WatchReports(deep_watch, arena, "sub/below.txt"));
        fs::MakeDirectories(arena, StringFormat(arena, "%S/fresh/inner", watched));
        Platform::SleepMilliseconds(100);
        WriteText(StringFormat(arena, "%S/fresh/inner/late.txt", watched), "3");
        Check("a file in a folder made after the watch began is reported", WatchReports(deep_watch, arena, "fresh/inner/late.txt"));
        String8 moved_away = StringFormat(arena, "%S/moved-away", root);
        fs::MovePath(StringFormat(arena, "%S/fresh", watched), moved_away, false);
        Check("a folder moved out is reported as a change", WatchReports(deep_watch, arena, "fresh"));
        WriteText(StringFormat(arena, "%S/inner/outside.txt", moved_away), "4");
        WriteText(StringFormat(arena, "%S/marker.txt", watched), "5");
        f64 last = 0.0, first = 0.0;
        bool seen_marker = false, seen_outside = false;
        for (u32 waited = 0; waited < 50 && !seen_marker; waited++) {
            if (fs::DirectoryWatchHasChanges(deep_watch, &last, &first)) {
                fs::DirectoryWatchChanges changes = fs::DirectoryWatchTakeChanges(deep_watch, arena);
                for (u32 index = 0; index < changes.path_count; index++) {
                    seen_marker = seen_marker || StringEqual(changes.paths[index], S("marker.txt"));
                    seen_outside = seen_outside || StringEndsWith(changes.paths[index], S("outside.txt"));
                }
            }
            Platform::SleepMilliseconds(20);
        }
        Check("what happens in it after it was moved out is no longer reported", seen_marker && !seen_outside);
        TempArena scratch = ScratchBegin(&arena, 1);
        system((const char*)StringFormat(scratch.arena, "rm -rf '%S'", watched).ptr);
        ScratchEnd(scratch);
        bool lost = false;
        Check("a watched folder that is deleted is reported as lost", WatchReports(deep_watch, arena, nullptr, &lost) && lost);
        fs::DirectoryWatchStop(deep_watch);
    }

    // ---- the crash report, from a child that goes wrong on purpose
    String8 crash_home = StringFormat(arena, "%S/crash", root);
    fs::MakeDirectories(arena, crash_home);
    pid_t child = fork();
    if (child == 0) {
        freopen("/dev/null", "w", stderr);
        Platform::SetCrashReportDirectory((const char*)crash_home.ptr);
        Platform::SetCrashContext("what the program was doing");
        Platform::InstallCrashHandler();
        volatile int* nowhere = nullptr;
        *nowhere = 1;
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    Platform::SetCrashReportDirectory((const char*)crash_home.ptr);
    fs::Directory reports = fs::ReadDirEntries(arena, StringFormat(arena, "%S/crashes", crash_home));
    String8 report = {};
    if (reports.entry_count == 1) {
        fs::ReadEntireFile(arena, StringFormat(arena, "%S/crashes/%S", crash_home, reports.entries[0].name), &report);
    }
    Check("a crash ends the program by its signal and leaves one report, which is counted", WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV && reports.entry_count == 1 && Platform::CrashReportCount() == 1);
    Check("the report names the signal, what the program was doing, and the stack",
          report.count > 0 && strstr((const char*)report.ptr, "SIGSEGV") && strstr((const char*)report.ptr, "what the program was doing") && strstr((const char*)report.ptr, "addr2line") &&
              strstr((const char*)report.ptr, "main"));

    TempArena scratch = ScratchBegin(&arena, 1);
    system((const char*)StringFormat(scratch.arena, "rm -rf '%S'", root).ptr);
    ScratchEnd(scratch);
    printf("%s\n", g_failed ? "SOME CHECKS FAILED" : "all checks passed");
    return g_failed ? 1 : 0;
}
