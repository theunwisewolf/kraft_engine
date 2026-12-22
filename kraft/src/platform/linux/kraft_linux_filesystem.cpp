#include <platform/kraft_filesystem.h>
#include <platform/kraft_filesystem_internal.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <core/kraft_core_includes.h>

namespace kraft::fs {

// Copies `path` into `out` with a zero after it, as the system calls want; false when it does not fit
static bool LinuxPath(char* out, u64 capacity, String8 path) {
    if (path.count >= capacity) {
        return false;
    }

    MemCpy(out, path.ptr, path.count);
    out[path.count] = 0;

    return true;
}

KRAFT_API bool FileExists(String8 path) {
    char native[PATH_MAX];
    struct stat info;

    return LinuxPath(native, sizeof(native), path) && stat(native, &info) == 0 && !S_ISDIR(info.st_mode);
}

KRAFT_API bool FileSize(String8 path, u64* out_size) {
    *out_size = 0;
    char native[PATH_MAX];
    struct stat info;
    if (!LinuxPath(native, sizeof(native), path) || stat(native, &info) != 0 || S_ISDIR(info.st_mode)) {
        return false;
    }

    *out_size = (u64)info.st_size;

    return true;
}

KRAFT_API bool DirectoryExists(String8 path) {
    char native[PATH_MAX];
    struct stat info;

    return LinuxPath(native, sizeof(native), path) && stat(native, &info) == 0 && S_ISDIR(info.st_mode);
}

KRAFT_API bool MakeDirectory(String8 path) {
    char native[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path)) {
        return false;
    }

    return mkdir(native, 0755) == 0 || errno == EEXIST;
}

KRAFT_API bool MakeDirectories(ArenaAllocator* arena, String8 path) {
    TempArena scratch = ScratchBegin(&arena, 1);
    String8 cleaned = CleanPath(scratch.arena, path);
    bool ok = true;

    for (u64 index = 1; index < cleaned.count && ok; index++) {
        if (cleaned.str[index] != '/') {
            continue;
        }

        ok = MakeDirectory(String8FromPtrAndLength(cleaned.ptr, index));
    }

    if (ok) {
        ok = MakeDirectory(cleaned);
    }
    ScratchEnd(scratch);

    return ok;
}

KRAFT_API bool RemoveFile(String8 path) {
    char native[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path)) {
        return false;
    }

    return unlink(native) == 0 || errno == ENOENT || errno == ENOTDIR;
}

KRAFT_API bool RemoveEmptyDirectory(String8 path) {
    char native[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path)) {
        return false;
    }

    if (rmdir(native) == 0 || errno == ENOENT) {
        return true;
    }

    // ENOTDIR comes for a file or a link, which is not gone, and for a path through a file, which is
    struct stat info;
    return errno == ENOTDIR && lstat(native, &info) != 0;
}

KRAFT_API bool MovePath(String8 from, String8 to, bool replace_existing) {
    char native_from[PATH_MAX];
    char native_to[PATH_MAX];
    if (!LinuxPath(native_from, sizeof(native_from), from) || !LinuxPath(native_to, sizeof(native_to), to)) {
        return false;
    }

    // rename replaces what is at `to`; without `replace_existing`, RENAME_NOREPLACE makes it fail instead
    if (replace_existing) {
        return rename(native_from, native_to) == 0;
    }

    // 1 is RENAME_NOREPLACE, which older C libraries do not name
    if (syscall(SYS_renameat2, AT_FDCWD, native_from, AT_FDCWD, native_to, 1) == 0) {
        return true;
    }

    // A file system without RENAME_NOREPLACE gets a check and then a rename, between which something could still
    // appear at `to`
    if (errno != EINVAL && errno != ENOSYS) {
        return false;
    }

    struct stat info;
    return lstat(native_to, &info) != 0 && errno == ENOENT && rename(native_from, native_to) == 0;
}

// Moves `path` to the freedesktop.org trash in the person's home: the file goes into Trash/files, and a note of where
// it was and when into Trash/info, which a file manager restores it from
// Returns false for something on another file system than the home, which is not moved
KRAFT_API bool MoveToTrash(String8 path) {
    char native[PATH_MAX];
    char absolute[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path) || path.count == 0) {
        return false;
    }

    if (native[0] == '/') {
        kraft_snprintf(absolute, sizeof(absolute), "%s", native);
    } else {
        char working[PATH_MAX];
        if (!getcwd(working, sizeof(working)) || kraft_snprintf(absolute, sizeof(absolute), "%s/%s", working, native) >= (int)sizeof(absolute)) {
            return false;
        }
    }

    u64 length = strlen(absolute);
    while (length > 1 && absolute[length - 1] == '/') {
        absolute[--length] = 0;
    }

    const char* name = strrchr(absolute, '/');
    name = name ? name + 1 : absolute;

    const char* data_home = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    char trash[PATH_MAX];
    if (data_home && data_home[0] == '/') {
        kraft_snprintf(trash, sizeof(trash), "%s/Trash", data_home);
    } else if (home && home[0]) {
        kraft_snprintf(trash, sizeof(trash), "%s/.local/share/Trash", home);
    } else {
        return false;
    }

    char files[PATH_MAX];
    char notes[PATH_MAX];
    kraft_snprintf(files, sizeof(files), "%s/files", trash);
    kraft_snprintf(notes, sizeof(notes), "%s/info", trash);
    TempArena scratch = ScratchBegin(0, 0);
    bool made = MakeDirectories(scratch.arena, String8FromCString(files)) && MakeDirectories(scratch.arena, String8FromCString(notes));
    ScratchEnd(scratch);
    if (!made) {
        return false;
    }

    // The note is made first, and only where none exists, so it alone decides the name
    // Two things trashed under one name never overwrite each other; the second becomes "name.2"
    for (u32 attempt = 1; attempt < 1000; attempt++) {
        char trashed_name[NAME_MAX + 1];
        int name_length = attempt == 1 ? kraft_snprintf(trashed_name, sizeof(trashed_name), "%s", name) : kraft_snprintf(trashed_name, sizeof(trashed_name), "%s.%u", name, attempt);
        char note_path[PATH_MAX];
        char file_path[PATH_MAX];
        if (name_length >= (int)sizeof(trashed_name) || kraft_snprintf(note_path, sizeof(note_path), "%s/%s.trashinfo", notes, trashed_name) >= (int)sizeof(note_path) ||
            kraft_snprintf(file_path, sizeof(file_path), "%s/%s", files, trashed_name) >= (int)sizeof(file_path)) {
            return false;
        }

        int note = open(note_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (note < 0) {
            if (errno == EEXIST) {
                continue;
            }

            return false;
        }

        // The path is written as a URL's path is: everything but letters, digits and a few marks as %XX
        char text[PATH_MAX * 3 + 128];
        int used = kraft_snprintf(text, sizeof(text), "[Trash Info]\nPath=");
        for (u64 index = 0; index < length; index++) {
            u8 character = (u8)absolute[index];
            bool plain = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') ||
                         character == '/' || character == '-' || character == '_' || character == '.' || character == '~';
            used += plain ? kraft_snprintf(text + used, sizeof(text) - used, "%c", character) : kraft_snprintf(text + used, sizeof(text) - used, "%%%02X", character);
        }

        time_t now_seconds = time(nullptr);
        struct tm now = {};
        localtime_r(&now_seconds, &now);
        used += kraft_snprintf(text + used, sizeof(text) - used, "\nDeletionDate=%04d-%02d-%02dT%02d:%02d:%02d\n", now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec);
        bool noted = write(note, text, (size_t)used) == used;
        close(note);
        if (noted && rename(absolute, file_path) == 0) {
            return true;
        }

        unlink(note_path);
        return false;
    }

    return false;
}

KRAFT_API bool IsLink(String8 path) {
    char native[PATH_MAX];
    struct stat info;

    return LinuxPath(native, sizeof(native), path) && lstat(native, &info) == 0 && S_ISLNK(info.st_mode);
}

KRAFT_API bool ReadLink(ArenaAllocator* arena, String8 path, LinkInfo* out) {
    *out = {};
    char native[PATH_MAX];
    char target[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path)) {
        return false;
    }

    ssize_t length = readlink(native, target, sizeof(target) - 1);
    if (length < 0) {
        return false;
    }

    struct stat info;
    out->target = ArenaPushString8Copy(arena, String8FromPtrAndLength((u8*)target, (u64)length));
    out->directory = stat(native, &info) == 0 && S_ISDIR(info.st_mode);

    return true;
}

KRAFT_API bool MakeLink(String8 path, const LinkInfo* link) {
    char native[PATH_MAX];
    char target[PATH_MAX];

    return LinuxPath(native, sizeof(native), path) && LinuxPath(target, sizeof(target), link->target) && symlink(target, native) == 0;
}

KRAFT_API bool RemoveLink(String8 path) {
    char native[PATH_MAX];
    struct stat info;
    if (!LinuxPath(native, sizeof(native), path)) {
        return false;
    }

    if (lstat(native, &info) != 0) {
        return errno == ENOENT;
    }

    return S_ISLNK(info.st_mode) && unlink(native) == 0;
}

KRAFT_API bool GetFileIdentity(String8 path, FileIdentity* out) {
    *out = {};
    char native[PATH_MAX];
    struct stat info;
    if (!LinuxPath(native, sizeof(native), path) || stat(native, &info) != 0) {
        return false;
    }

    out->volume = (u64)info.st_dev;
    out->index = (u64)info.st_ino;

    return true;
}

KRAFT_API FileReadStatus ReadEntireFile(ArenaAllocator* arena, String8 path, String8* out_contents) {
    *out_contents = String8{};
    char native[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path)) {
        return FILE_READ_STATUS_MISSING;
    }

    int file = open(native, O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return errno == ENOENT || errno == ENOTDIR ? FILE_READ_STATUS_MISSING : FILE_READ_STATUS_BUSY;
    }

    struct stat info;
    if (fstat(file, &info) != 0 || S_ISDIR(info.st_mode) || info.st_size < 0 || info.st_size > 0x7FFFFFFF) {
        close(file);
        return FILE_READ_STATUS_BUSY;
    }

    u64 capacity = (u64)info.st_size;
    u8* bytes = ArenaPushArrayNoZero(arena, u8, capacity + 1);
    u64 total = 0;
    while (total < capacity) {
        ssize_t got = read(file, bytes + total, capacity - total);
        if (got < 0 && errno == EINTR) {
            continue;
        }

        if (got <= 0) {
            break;
        }
        total += (u64)got;
    }
    close(file);
    bytes[total] = 0;
    *out_contents = String8FromPtrAndLength(bytes, total);

    return FILE_READ_STATUS_OK;
}

//
// Directory listing
//

// What is known about one entry; `name` belongs to the listing and is only good during the visit
struct LinuxListingEntry {
    const char* name;
    u64 name_length;
    bool is_directory;
    bool is_link;
    u64 size;
    u64 modified_time;
};

typedef void LinuxListingVisit(LinuxListingEntry* entry, void* user);

// Calls `visit` for every entry of `directory` but . and ..; false when the directory cannot be opened
static bool LinuxListDirectory(const char* directory, LinuxListingVisit* visit, void* user) {
    DIR* listing = opendir(directory);
    if (!listing) {
        return false;
    }

    int directory_file = dirfd(listing);
    for (struct dirent* item = readdir(listing); item; item = readdir(listing)) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) {
            continue;
        }

        struct stat info;
        if (fstatat(directory_file, item->d_name, &info, AT_SYMLINK_NOFOLLOW) != 0) {
            continue;
        }

        LinuxListingEntry entry = {};
        entry.name = item->d_name;
        entry.name_length = strlen(item->d_name);
        entry.is_directory = S_ISDIR(info.st_mode);
        entry.size = S_ISREG(info.st_mode) && info.st_size > 0 ? (u64)info.st_size : 0;
        entry.modified_time = info.st_mtim.tv_sec > 0 ? (u64)info.st_mtim.tv_sec : 0;

        // A link reads as what it points to; one to nothing is neither a directory nor sized
        if (S_ISLNK(info.st_mode)) {
            struct stat target;
            entry.is_link = true;
            entry.size = 0;
            if (fstatat(directory_file, item->d_name, &target, 0) == 0) {
                entry.is_directory = S_ISDIR(target.st_mode);
                entry.size = S_ISREG(target.st_mode) ? (u64)target.st_size : 0;
                entry.modified_time = (u64)target.st_mtim.tv_sec;
            }
        }

        visit(&entry, user);
    }

    closedir(listing);

    return true;
}

struct LinuxListingNode {
    FileSystemEntry entry;
    LinuxListingNode* next;
};

struct LinuxListing {
    // Where the names go
    ArenaAllocator* arena;

    // Where the list is built before it becomes an array; scratch
    ArenaAllocator* nodes_arena;
    LinuxListingNode* first;
    LinuxListingNode* last;
    u32 count;
};

static void LinuxListingAdd(LinuxListingEntry* entry, void* user) {
    LinuxListing* listing = (LinuxListing*)user;
    LinuxListingNode* node = ArenaPush(listing->nodes_arena, LinuxListingNode);
    node->entry.name = ArenaPushString8Copy(listing->arena, String8FromPtrAndLength((u8*)entry->name, entry->name_length));
    node->entry.is_directory = entry->is_directory;
    node->entry.is_link = entry->is_link;
    node->entry.file_size = entry->is_directory ? 0 : entry->size;
    node->entry.modified_time = entry->modified_time;
    if (listing->last) {
        listing->last->next = node;
    } else {
        listing->first = node;
    }

    listing->last = node;
    listing->count++;
}

// The order callers expect from ReadDirEntries: by name with ASCII letters folded to upper case, so "a_b" follows "ab"
// Names that differ only in case are ordered by their bytes
static int LinuxListingCompare(const void* left, const void* right) {
    String8 a = ((const FileSystemEntry*)left)->name;
    String8 b = ((const FileSystemEntry*)right)->name;
    u64 count = a.count < b.count ? a.count : b.count;
    for (u64 index = 0; index < count; index++) {
        u8 a_character = a.ptr[index] >= 'a' && a.ptr[index] <= 'z' ? a.ptr[index] - 32 : a.ptr[index];
        u8 b_character = b.ptr[index] >= 'a' && b.ptr[index] <= 'z' ? b.ptr[index] - 32 : b.ptr[index];
        if (a_character != b_character) {
            return a_character < b_character ? -1 : 1;
        }
    }

    if (a.count != b.count) {
        return a.count < b.count ? -1 : 1;
    }

    return MemCmp(a.ptr, b.ptr, a.count);
}

static void LinuxListingCountFile(LinuxListingEntry* entry, void* user) {
    if (!entry->is_directory) {
        (*(u32*)user)++;
    }
}

KRAFT_API Directory ReadDirEntries(ArenaAllocator* arena, String8 path) {
    Directory result = {};
    char native[PATH_MAX];
    if (!LinuxPath(native, sizeof(native), path)) {
        return result;
    }

    TempArena scratch = ScratchBegin(&arena, 1);
    LinuxListing listing = {};
    listing.arena = arena;
    listing.nodes_arena = scratch.arena;
    if (LinuxListDirectory(native, LinuxListingAdd, &listing) && listing.count > 0) {
        result.entries = ArenaPushArray(arena, FileSystemEntry, listing.count);
        for (LinuxListingNode* node = listing.first; node; node = node->next) {
            result.entries[result.entry_count++] = node->entry;
        }

        // readdir hands entries back in no particular order
        qsort(result.entries, result.entry_count, sizeof(FileSystemEntry), LinuxListingCompare);
    }
    ScratchEnd(scratch);

    return result;
}

KRAFT_API u32 GetFileCount(String8 path) {
    char native[PATH_MAX];
    u32 count = 0;
    if (LinuxPath(native, sizeof(native), path)) {
        LinuxListDirectory(native, LinuxListingCountFile, &count);
    }

    return count;
}

KRAFT_API Directory ReadDir(ArenaAllocator* arena, String8 path) {
    Directory listing = ReadDirEntries(arena, path);
    u32 file_count = 0;
    for (u32 index = 0; index < listing.entry_count; index++) {
        if (!listing.entries[index].is_directory) {
            listing.entries[file_count++] = listing.entries[index];
        }
    }

    listing.entry_count = file_count;

    return listing;
}

//
// Directory watch
//

// One directory a watch has under its root, found by its inotify watch number
// inotify watches one directory at a time and names it in each event by that number
struct LinuxWatchedDirectory {
    // False once inotify has dropped it or it was moved away
    bool watched;

    // From the root with forward slashes; empty for the root itself
    String8 relative_path;
};

struct LinuxDirectoryWatch {
    int inotify;

    // An eventfd that wakes the watch's thread to stop
    int stop;
    Thread thread;

    // Without a slash at the end
    char root[PATH_MAX];
    u64 root_length;
    int root_descriptor;

    // Indexed by inotify watch number
    LinuxWatchedDirectory* directories;
    u32 directory_capacity;
};

static const u32 g_linux_watch_events = IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF;

// Starts watching one directory under the root and, when the watch is recursive, every directory below it
// With `changed`, everything found below is reported as changed, as it may have arrived before the watch did
// Runs without a thread context once the watch's thread has started, so it neither logs nor takes scratch memory
static void LinuxWatchAdd(DirectoryWatch* watch, String8 relative_path, bool changed) {
    LinuxDirectoryWatch* platform = (LinuxDirectoryWatch*)watch->platform;
    char full[PATH_MAX];
    int length = relative_path.count > 0 ? kraft_snprintf(full, sizeof(full), "%s/%.*s", platform->root, (int)relative_path.count, (const char*)relative_path.ptr)
                                         : kraft_snprintf(full, sizeof(full), "%s", platform->root);
    if (length >= (int)sizeof(full)) {
        return;
    }

    int descriptor = inotify_add_watch(platform->inotify, full, g_linux_watch_events | IN_ONLYDIR);
    if (descriptor < 0) {
        return;
    }

    if ((u32)descriptor >= platform->directory_capacity) {
        u32 capacity = platform->directory_capacity ? platform->directory_capacity : 64;
        while (capacity <= (u32)descriptor) {
            capacity *= 2;
        }

        LinuxWatchedDirectory* grown = ArenaPushArray(watch->arena, LinuxWatchedDirectory, capacity);
        if (platform->directories) {
            MemCpy(grown, platform->directories, sizeof(LinuxWatchedDirectory) * platform->directory_capacity);
        }

        platform->directories = grown;
        platform->directory_capacity = capacity;
    }

    LinuxWatchedDirectory* directory = &platform->directories[descriptor];
    directory->watched = true;
    directory->relative_path = ArenaPushString8Copy(watch->arena, relative_path);
    if (relative_path.count == 0) {
        platform->root_descriptor = descriptor;
    }

    if (!watch->recursive) {
        return;
    }

    DIR* listing = opendir(full);
    if (!listing) {
        return;
    }

    for (struct dirent* item = readdir(listing); item; item = readdir(listing)) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) {
            continue;
        }

        char below[PATH_MAX];
        int below_length = relative_path.count > 0 ? kraft_snprintf(below, sizeof(below), "%.*s/%s", (int)relative_path.count, (const char*)relative_path.ptr, item->d_name)
                                                   : kraft_snprintf(below, sizeof(below), "%s", item->d_name);
        if (below_length >= (int)sizeof(below)) {
            continue;
        }

        String8 below_path = String8FromPtrAndLength((u8*)below, (u64)below_length);
        if (changed && (!watch->ignore || !watch->ignore(below_path))) {
            DirectoryWatchPush(watch, below_path);
        }

        // A link to a directory is not followed, which is what keeps a link back up the tree from going round
        struct stat info;
        if (fstatat(dirfd(listing), item->d_name, &info, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(info.st_mode)) {
            LinuxWatchAdd(watch, below_path, changed);
        }
    }

    closedir(listing);
}

// Stops watching a directory that was moved away, and every one below it: inotify would go on reporting them under
// the names they no longer have
static void LinuxWatchForget(LinuxDirectoryWatch* platform, String8 relative_path) {
    for (u32 descriptor = 0; descriptor < platform->directory_capacity; descriptor++) {
        LinuxWatchedDirectory* directory = &platform->directories[descriptor];
        String8 path = directory->relative_path;
        bool below = path.count > relative_path.count && path.ptr[relative_path.count] == '/' && MemCmp(path.ptr, relative_path.ptr, relative_path.count) == 0;
        bool same = path.count == relative_path.count && MemCmp(path.ptr, relative_path.ptr, path.count) == 0;
        if (directory->watched && (same || below)) {
            directory->watched = false;
            inotify_rm_watch(platform->inotify, (int)descriptor);
        }
    }
}

// Runs without a thread context, as the wake it calls does: nothing here logs or takes scratch memory
static KRAFT_THREAD_ENTRY(LinuxDirectoryWatchThread) {
    DirectoryWatch* watch = (DirectoryWatch*)user_data;
    LinuxDirectoryWatch* platform = (LinuxDirectoryWatch*)watch->platform;
    alignas(struct inotify_event) char events[KRAFT_SIZE_KB(16)];
    for (;;) {
        struct pollfd waiting[2] = {{platform->stop, POLLIN, 0}, {platform->inotify, POLLIN, 0}};
        if (poll(waiting, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }

            break;
        }

        if (waiting[0].revents) {
            return;
        }

        ssize_t bytes = read(platform->inotify, events, sizeof(events));
        if (bytes < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }

        MutexLock(&watch->lock);
        bool was_pending = DirectoryWatchHasPending(watch);
        u64 used_before = watch->queue_used;
        bool overflowed_before = watch->overflowed;
        bool lost_before = watch->lost;
        if (bytes <= 0) {
            watch->lost = true;
        }

        for (ssize_t at = 0; at < bytes;) {
            struct inotify_event* event = (struct inotify_event*)(events + at);
            at += (ssize_t)(sizeof(struct inotify_event) + event->len);
            if (event->mask & IN_Q_OVERFLOW) {
                watch->overflowed = true;
                continue;
            }

            if (event->wd < 0 || (u32)event->wd >= platform->directory_capacity) {
                continue;
            }

            // The root deleted, moved or unmounted ends the watch
            // A directory below that went the same way needs no report of its own: the directory it was in named it
            LinuxWatchedDirectory* directory = &platform->directories[event->wd];
            if (event->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT | IN_IGNORED)) {
                if (event->wd == platform->root_descriptor && directory->watched) {
                    watch->lost = true;
                }

                if (event->mask & IN_IGNORED) {
                    directory->watched = false;
                }

                continue;
            }

            if (!directory->watched || event->len == 0) {
                continue;
            }

            char relative[PATH_MAX];
            int length = directory->relative_path.count > 0
                             ? kraft_snprintf(relative, sizeof(relative), "%.*s/%s", (int)directory->relative_path.count, (const char*)directory->relative_path.ptr, event->name)
                             : kraft_snprintf(relative, sizeof(relative), "%s", event->name);
            if (length >= (int)sizeof(relative)) {
                continue;
            }

            String8 relative_path = String8FromPtrAndLength((u8*)relative, (u64)length);
            if (!watch->ignore || !watch->ignore(relative_path)) {
                DirectoryWatchPush(watch, relative_path);
            }

            if (watch->recursive && (event->mask & IN_ISDIR)) {
                if (event->mask & IN_MOVED_FROM) {
                    LinuxWatchForget(platform, relative_path);
                } else if (event->mask & (IN_CREATE | IN_MOVED_TO)) {
                    LinuxWatchAdd(watch, relative_path, true);
                }
            }
        }

        bool arrived = watch->queue_used != used_before || watch->overflowed != overflowed_before || watch->lost != lost_before;
        if (arrived) {
            DirectoryWatchStamp(watch, was_pending);
        }

        bool lost = watch->lost;
        MutexUnlock(&watch->lock);

        if (arrived && watch->wake) {
            watch->wake();
        }

        if (lost) {
            return;
        }
    }
}

KRAFT_API DirectoryWatch* DirectoryWatchStart(String8 path, bool recursive, DirectoryWatchIgnore* ignore, DirectoryWatchWake* wake) {
    char native[PATH_MAX];
    struct stat info;
    if (!LinuxPath(native, sizeof(native), path) || stat(native, &info) != 0 || !S_ISDIR(info.st_mode)) {
        KWARN("[DirectoryWatch]: cannot watch %S (errno %d)", path, errno);
        return nullptr;
    }

    int inotify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    int stop = eventfd(0, EFD_CLOEXEC);
    if (inotify < 0 || stop < 0) {
        KWARN("[DirectoryWatch]: cannot watch %S (errno %d)", path, errno);
        if (inotify >= 0) {
            close(inotify);
        }

        if (stop >= 0) {
            close(stop);
        }

        return nullptr;
    }

    DirectoryWatch* watch = DirectoryWatchCreate(recursive, ignore, wake);
    LinuxDirectoryWatch* platform = ArenaPush(watch->arena, LinuxDirectoryWatch);
    platform->inotify = inotify;
    platform->stop = stop;
    platform->root_descriptor = -1;
    platform->root_length = strlen(native);
    while (platform->root_length > 1 && native[platform->root_length - 1] == '/') {
        platform->root_length--;
    }

    MemCpy(platform->root, native, platform->root_length);
    platform->root[platform->root_length] = 0;
    watch->platform = platform;

    LinuxWatchAdd(watch, String8{}, false);
    if (platform->root_descriptor >= 0) {
        platform->thread = ThreadLaunch(LinuxDirectoryWatchThread, watch, String8Raw("directory watch"));
    }

    if (!platform->thread.handle) {
        KWARN("[DirectoryWatch]: cannot start watching %S", path);
        close(inotify);
        close(stop);
        DirectoryWatchDestroy(watch);
        return nullptr;
    }

    return watch;
}

KRAFT_API void DirectoryWatchStop(DirectoryWatch* watch) {
    if (!watch) {
        return;
    }

    LinuxDirectoryWatch* platform = (LinuxDirectoryWatch*)watch->platform;
    u64 one = 1;
    write(platform->stop, &one, sizeof(one));
    ThreadJoin(platform->thread);
    close(platform->inotify);
    close(platform->stop);
    DirectoryWatchDestroy(watch);
}

} // namespace kraft::fs
