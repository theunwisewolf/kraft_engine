// Bakes the icons the app actually uses into one coverage atlas (PNG) and a generated header.
// Build tool, not part of the app: the app only ever loads the baked PNG.
//
//   icon_baker <icons_dir> <source_dirs> <out_png> <out_header> <size> [size ...]
//
// Every .svg in icons_dir becomes an IconId, so any vendored icon compiles and autocompletes, but only
// the ones referenced as ICON_<NAME> somewhere under the source directories are rasterized and packed. That
// keeps the atlas at a few hundred KB of texture instead of tens of megabytes when thousands are vendored.
// source_dirs is one directory, or several joined as PATH joins them: with ';' on Windows and ':' elsewhere,
// for an app built from its own source and from another's that draws icons too.
//
// The header is the one Pigeon's icon code (pigeon_icons.cpp) reads, names and all, as written by the baker
// in Pigeon's tools that this one was copied from; given one directory, the two write the same files.
//
// Each used icon is rasterized once per size, so a 16px icon is crisp rather than a scaled 24px one.
// The atlas stores coverage in the alpha channel with white RGB, exactly like the font atlas, so the
// app tints icons with a theme color when drawing.
//
// Every used icon is baked at the sizes given here, unless icons_dir/sizes.txt lists it: then it is baked at
// exactly the sizes there, one icon a line ("grpc 11 14 16 19 22"), for an icon the sheet draws at a size of
// its own and nowhere at the others.

#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define PATH_SEPARATOR "\\"
#else
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#define MAX_PATH PATH_MAX
#define PATH_SEPARATOR "/"
#endif

#define NANOSVG_IMPLEMENTATION
#define NANOSVG_ALL_COLOR_KEYWORDS
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"

// stb_rect_pack sorts with qsort, which leaves sprites of the same size in an order that differs from one C library
// to the next, so the generated header would change with the platform it was built on. This sort keeps them in the
// order they were given.
static void StableSort(void* base, size_t count, size_t size, int (*compare)(const void*, const void*)) {
    unsigned char held[64];
    unsigned char* items = (unsigned char*)base;
    if (size > sizeof(held))
        abort();
    for (size_t index = 1; index < count; index++) {
        memcpy(held, items + index * size, size);
        size_t at = index;
        while (at > 0 && compare(items + (at - 1) * size, held) > 0) {
            memcpy(items + at * size, items + (at - 1) * size, size);
            at--;
        }
        memcpy(items + at * size, held, size);
    }
}

#define STBRP_SORT StableSort
#define STB_RECT_PACK_IMPLEMENTATION
#include "stb_rect_pack.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

// Matches PIGEON_FONT_COVERAGE_GAMMA: coverage is blended in sRGB space, so thin strokes read lighter
// than they should on a dark background. Pre-boosting here keeps icon weight consistent with text.
#ifndef COVERAGE_GAMMA
#define COVERAGE_GAMMA 1.6f
#endif

#ifndef SUPERSAMPLE
#define SUPERSAMPLE 4
#endif

#define MAX_ICONS 4096
#define MAX_SIZES 16
#define SPRITE_PADDING 2

typedef struct {
    char           name[64];
    char           enum_name[80];
    int            used;
    int            size_count;
    int            sizes[MAX_SIZES]; // ascending
    unsigned char* coverage[MAX_SIZES];
    int            width[MAX_SIZES];
    int            height[MAX_SIZES];
    int            x[MAX_SIZES];
    int            y[MAX_SIZES];
    int            shifted[MAX_SIZES]; // drawn half a pixel right and down of the sprite's middle
} Icon;

typedef struct {
    unsigned char* data;
    size_t         count;
    size_t         capacity;
} Buffer;

static Icon* g_icons;
static int   g_icon_count;

static void BufferAppend(Buffer* buffer, const void* data, size_t size) {
    if (buffer->count + size > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity * 2 : 65536;
        while (capacity < buffer->count + size)
            capacity *= 2;
        buffer->data = (unsigned char*)realloc(buffer->data, capacity);
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->count, data, size);
    buffer->count += size;
}

static void BufferAppendFormat(Buffer* buffer, const char* format, ...) {
    char text[2048];
    va_list args;
    va_start(args, format);
    int written = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (written > 0)
        BufferAppend(buffer, text, (size_t)written);
}

static void BufferWriteCallback(void* context, void* data, int size) {
    BufferAppend((Buffer*)context, data, (size_t)size);
}

// Keeps build times down and avoids touching the unity build when nothing about the icons changed.
static int WriteIfChanged(const char* path, const void* data, size_t size) {
    FILE* existing = fopen(path, "rb");
    if (existing) {
        fseek(existing, 0, SEEK_END);
        long existing_size = ftell(existing);
        fseek(existing, 0, SEEK_SET);
        if (existing_size == (long)size) {
            unsigned char* previous = (unsigned char*)malloc(size ? size : 1);
            size_t read = fread(previous, 1, size, existing);
            int same = read == size && memcmp(previous, data, size) == 0;
            free(previous);
            fclose(existing);
            if (same)
                return 0;
        } else {
            fclose(existing);
        }
    }

    FILE* out = fopen(path, "wb");
    if (!out) {
        fprintf(stderr, "[icons] cannot write %s\n", path);
        exit(1);
    }
    fwrite(data, 1, size, out);
    fclose(out);
    return 1;
}

static char* ReadFileZeroTerminated(const char* path, long* out_size) {
    FILE* file = fopen(path, "rb");
    if (!file)
        return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char* data = (char*)malloc((size_t)size + 1);
    fread(data, 1, (size_t)size, file);
    data[size] = 0;
    fclose(file);
    if (out_size)
        *out_size = size;
    return data;
}

// nanosvg has no notion of currentColor, which every Lucide icon uses for its stroke. Only the
// coverage matters here, so any opaque color works.
static char* SubstituteCurrentColor(char* source) {
    const char* needle = "currentColor";
    const char* replacement = "#000000";
    size_t needle_length = strlen(needle);
    size_t replacement_length = strlen(replacement);
    size_t source_length = strlen(source);
    char* out = (char*)malloc(source_length + 1);
    size_t write = 0;
    for (size_t read = 0; read < source_length;) {
        if (strncmp(source + read, needle, needle_length) == 0) {
            memcpy(out + write, replacement, replacement_length);
            write += replacement_length;
            read += needle_length;
        } else {
            out[write++] = source[read++];
        }
    }
    out[write] = 0;
    free(source);
    return out;
}

static int CompareIconName(const void* left, const void* right) {
    return strcmp(((const Icon*)left)->name, ((const Icon*)right)->name);
}

static int IsIdentifierCharacter(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') || character == '_';
}

static void MarkUsedIconsInText(const char* text) {
    const char* needle = "ICON_";
    size_t needle_length = strlen(needle);
    for (const char* cursor = text; (cursor = strstr(cursor, needle)) != NULL; cursor += needle_length) {
        // PIGEON_ICON_ATLAS_WIDTH and friends also contain "ICON_", so require an identifier boundary.
        if (cursor != text && IsIdentifierCharacter(cursor[-1]))
            continue;
        char token[80];
        size_t length = 0;
        while (length < sizeof(token) - 1 && IsIdentifierCharacter(cursor[length]))
            length++;
        memcpy(token, cursor, length);
        token[length] = 0;
        for (int index = 0; index < g_icon_count; index++) {
            if (strcmp(g_icons[index].enum_name, token) == 0) {
                g_icons[index].used = 1;
                break;
            }
        }
    }
}

static int HasSourceExtension(const char* name) {
    const char* dot = strrchr(name, '.');
    if (!dot)
        return 0;
    return strcmp(dot, ".c") == 0 || strcmp(dot, ".cpp") == 0 || strcmp(dot, ".h") == 0 || strcmp(dot, ".inl") == 0;
}

typedef void DirectoryVisit(const char* directory, const char* name, int is_directory, void* context);

// Calls visit for every entry in directory but . and ..; returns 0 if it cannot be read.
static int ListDirectory(const char* directory, DirectoryVisit* visit, void* context) {
#ifdef _WIN32
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof(pattern), "%s\\*", directory);
    WIN32_FIND_DATAA find_data;
    HANDLE find_handle = FindFirstFileA(pattern, &find_data);
    if (find_handle == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (strcmp(find_data.cFileName, ".") == 0 || strcmp(find_data.cFileName, "..") == 0)
            continue;
        visit(directory, find_data.cFileName, (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, context);
    } while (FindNextFileA(find_handle, &find_data));
    FindClose(find_handle);
#else
    DIR* listing = opendir(directory);
    if (!listing)
        return 0;
    for (struct dirent* entry = readdir(listing); entry; entry = readdir(listing)) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        int is_directory = entry->d_type == DT_DIR;
        if (entry->d_type == DT_UNKNOWN) {
            char path[MAX_PATH];
            struct stat info;
            snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
            is_directory = stat(path, &info) == 0 && S_ISDIR(info.st_mode);
        }
        visit(directory, entry->d_name, is_directory, context);
    }
    closedir(listing);
#endif
    return 1;
}

static void ScanSourceEntry(const char* directory, const char* name, int is_directory, void* context) {
    const char* skip_file_name = (const char*)context;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s" PATH_SEPARATOR "%s", directory, name);
    if (is_directory) {
        ListDirectory(path, ScanSourceEntry, context);
    } else if (HasSourceExtension(name) && strcmp(name, skip_file_name) != 0) {
        char* text = ReadFileZeroTerminated(path, NULL);
        if (text) {
            MarkUsedIconsInText(text);
            free(text);
        }
    }
}

#ifdef _WIN32
#define SOURCE_LIST_SEPARATOR ';'
#else
#define SOURCE_LIST_SEPARATOR ':'
#endif

// Scans each directory of the list. Returns how many of them could be read.
static int ScanSourceDirectories(const char* directories, const char* skip_file_name) {
    int scanned = 0;
    const char* start = directories;
    for (;;) {
        const char* end = strchr(start, SOURCE_LIST_SEPARATOR);
        size_t length = end ? (size_t)(end - start) : strlen(start);
        if (length > 0 && length < MAX_PATH) {
            char directory[MAX_PATH];
            memcpy(directory, start, length);
            directory[length] = 0;
            if (ListDirectory(directory, ScanSourceEntry, (void*)skip_file_name)) {
                scanned++;
            } else {
                fprintf(stderr, "[icons] %s cannot be read\n", directory);
            }
        }
        if (!end) {
            return scanned;
        }
        start = end + 1;
    }
}

static void AddIconEntry(const char* directory, const char* name, int is_directory, void* context) {
    (void)directory;
    (void)context;
    size_t length = strlen(name);
    if (is_directory || length <= 4 || strcmp(name + length - 4, ".svg") != 0 || g_icon_count >= MAX_ICONS)
        return;
    Icon* icon = &g_icons[g_icon_count++];
    snprintf(icon->name, sizeof(icon->name), "%.*s", (int)(length - 4), name);
}

static void IconAddSize(Icon* icon, int size) {
    if (size <= 0 || icon->size_count >= MAX_SIZES)
        return;
    int at = 0;
    while (at < icon->size_count && icon->sizes[at] < size)
        at++;
    if (at < icon->size_count && icon->sizes[at] == size)
        return;
    for (int index = icon->size_count; index > at; index--)
        icon->sizes[index] = icon->sizes[index - 1];
    icon->sizes[at] = size;
    icon->size_count++;
}

// "name size size ..." a line, which replaces that icon's sizes; a line starting with # and a blank one are
// skipped. Only a used icon is baked at all.
static void ReadExtraSizes(const char* icons_directory) {
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s" PATH_SEPARATOR "sizes.txt", icons_directory);
    char* text = ReadFileZeroTerminated(path, NULL);
    if (!text)
        return;
    for (char* line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (line[0] == '#')
            continue;
        char name[64];
        int consumed = 0;
        if (sscanf(line, "%63s%n", name, &consumed) != 1)
            continue;
        Icon* icon = NULL;
        for (int index = 0; index < g_icon_count && !icon; index++) {
            if (strcmp(g_icons[index].name, name) == 0)
                icon = &g_icons[index];
        }
        if (!icon) {
            fprintf(stderr, "[icons] sizes.txt names %s, which is not an icon\n", name);
            continue;
        }
        const char* cursor = line + consumed;
        int size = 0;
        int read = 0;
        icon->size_count = 0;
        while (sscanf(cursor, "%d%n", &size, &read) == 1) {
            if (icon->used)
                IconAddSize(icon, size);
            cursor += read;
        }
    }
    free(text);
}

static const char* PathBaseName(const char* path) {
    const char* base = path;
    for (const char* cursor = path; *cursor; cursor++) {
        if (*cursor == '\\' || *cursor == '/')
            base = cursor + 1;
    }
    return base;
}

int main(int argc, char** argv) {
    if (argc < 6) {
        fprintf(stderr, "usage: icon_baker <icons_dir> <source_dirs> <out_png> <out_header> <size> [size ...]\n");
        return 1;
    }
    const char* icons_directory = argv[1];
    const char* source_directory = argv[2];
    const char* out_png = argv[3];
    const char* out_header = argv[4];
    int sizes[MAX_SIZES];
    int size_count = 0;
    for (int index = 5; index < argc && size_count < MAX_SIZES; index++)
        sizes[size_count++] = atoi(argv[index]);

    g_icons = (Icon*)calloc(MAX_ICONS, sizeof(Icon));

    if (!ListDirectory(icons_directory, AddIconEntry, NULL) || g_icon_count == 0) {
        fprintf(stderr, "[icons] no .svg files in %s\n", icons_directory);
        return 1;
    }
    qsort(g_icons, (size_t)g_icon_count, sizeof(Icon), CompareIconName);

    for (int index = 0; index < g_icon_count; index++) {
        Icon* icon = &g_icons[index];
        snprintf(icon->enum_name, sizeof(icon->enum_name), "ICON_%s", icon->name);
        for (char* character = icon->enum_name; *character; character++) {
            if (*character == '-')
                *character = '_';
            else if (*character >= 'a' && *character <= 'z')
                *character = (char)(*character - 'a' + 'A');
        }
    }

    ScanSourceDirectories(source_directory, PathBaseName(out_header));
    for (int index = 0; index < g_icon_count; index++) {
        for (int size_index = 0; g_icons[index].used && size_index < size_count; size_index++)
            IconAddSize(&g_icons[index], sizes[size_index]);
    }
    ReadExtraSizes(icons_directory);

    unsigned char coverage_curve[256];
    for (int value = 0; value < 256; value++)
        coverage_curve[value] = (unsigned char)(powf((float)value / 255.0f, 1.0f / COVERAGE_GAMMA) * 255.0f + 0.5f);

    NSVGrasterizer* rasterizer = nsvgCreateRasterizer();
    int used_count = 0;
    for (int index = 0; index < g_icon_count; index++) {
        Icon* icon = &g_icons[index];
        if (!icon->used)
            continue;
        used_count++;

        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s" PATH_SEPARATOR "%s.svg", icons_directory, icon->name);
        char* source = ReadFileZeroTerminated(path, NULL);
        if (!source) {
            fprintf(stderr, "[icons] cannot read %s\n", path);
            return 1;
        }
        source = SubstituteCurrentColor(source);
        NSVGimage* image = nsvgParse(source, "px", 96.0f);
        free(source);
        if (!image || image->width <= 0.0f || image->height <= 0.0f) {
            fprintf(stderr, "[icons] cannot parse %s.svg\n", icon->name);
            return 1;
        }

        // Lucide draws 2-unit strokes on a 24-unit grid, so at 24px a stroke covers exactly two pixels,
        // but at 16px it becomes 1.33px and smears across two rows at partial coverage. Snap the stroke
        // to a whole number of pixels and, for odd thicknesses, shift by half a pixel so it lands inside
        // one pixel rather than straddling two.
        float design_stroke = 2.0f;
        int shape_count = 0;
        int stroked = 0;
        for (NSVGshape* shape = image->shapes; shape; shape = shape->next) {
            shape_count++;
            if (shape->stroke.type != NSVG_PAINT_NONE && shape->strokeWidth > 0.0f)
                stroked = 1;
        }
        float* design_widths = (float*)malloc(sizeof(float) * (size_t)(shape_count ? shape_count : 1));
        int shape_index = 0;
        for (NSVGshape* shape = image->shapes; shape; shape = shape->next, shape_index++) {
            design_widths[shape_index] = shape->strokeWidth;
            if (shape->strokeWidth > 0.0f && design_stroke == 2.0f)
                design_stroke = shape->strokeWidth;
        }

        for (int size_index = 0; size_index < icon->size_count; size_index++) {
            // The viewBox's shape is the sprite's: a square icon is size by size, and a wide one, such as a
            // wordmark, is size tall and as wide as it needs to be read.
            int size = icon->sizes[size_index];
            int width = (int)((float)size * image->width / image->height + 0.5f);
            if (width < 1)
                width = 1;
            float scale = (float)size / image->height;
            int thickness = (int)(design_stroke * scale + 0.5f);
            if (thickness < 1)
                thickness = 1;
            float snapped_stroke = (float)thickness / scale;
            shape_index = 0;
            for (NSVGshape* shape = image->shapes; shape; shape = shape->next, shape_index++) {
                if (design_widths[shape_index] > 0.0f)
                    shape->strokeWidth = snapped_stroke * (design_widths[shape_index] / design_stroke);
            }
            // nanosvg splits each output row into NSVG__SUBSAMPLES (5) scanlines, so a near-horizontal
            // edge can only land on six coverage levels and reads as a hard step. Rasterizing at
            // SUPERSAMPLE times the target and box-filtering down turns that into SUPERSAMPLE^2 * 5
            // levels, which is what makes diagonals and curves look smooth instead of chalky.
            // Only for strokes: a filled logo such as Postman's runs right up to the edges of its viewBox, and the
            // half-pixel shift would push its right and bottom edges off the sprite.
            float offset = stroked && (thickness % 2) ? 0.5f : 0.0f;
            int super_width = width * SUPERSAMPLE;
            int super_height = size * SUPERSAMPLE;
            unsigned char* rgba = (unsigned char*)calloc((size_t)super_width * super_height * 4, 1);
            nsvgRasterize(rasterizer, image, offset * SUPERSAMPLE, offset * SUPERSAMPLE, scale * SUPERSAMPLE, rgba, super_width, super_height, super_width * 4);
            unsigned char* coverage = (unsigned char*)malloc((size_t)width * size);
            for (int row = 0; row < size; row++) {
                for (int column = 0; column < width; column++) {
                    unsigned int total = 0;
                    for (int sub_row = 0; sub_row < SUPERSAMPLE; sub_row++) {
                        const unsigned char* source = rgba + (((size_t)row * SUPERSAMPLE + sub_row) * super_width + (size_t)column * SUPERSAMPLE) * 4;
                        for (int sub_column = 0; sub_column < SUPERSAMPLE; sub_column++)
                            total += source[sub_column * 4 + 3];
                    }
                    unsigned int averaged = (total + (SUPERSAMPLE * SUPERSAMPLE) / 2) / (SUPERSAMPLE * SUPERSAMPLE);
                    coverage[row * width + column] = coverage_curve[averaged];
                }
            }
            free(rgba);
            icon->coverage[size_index] = coverage;
            icon->width[size_index] = width;
            icon->height[size_index] = size;
            icon->shifted[size_index] = offset != 0.0f;
        }
        free(design_widths);
        nsvgDelete(image);
    }
    nsvgDeleteRasterizer(rasterizer);

    if (used_count == 0) {
        fprintf(stderr, "[icons] no ICON_* references found under %s\n", source_directory);
        return 1;
    }

    int sprite_count = 0;
    for (int index = 0; index < g_icon_count; index++) {
        if (g_icons[index].used)
            sprite_count += g_icons[index].size_count;
    }
    stbrp_rect* rects = (stbrp_rect*)calloc((size_t)sprite_count, sizeof(stbrp_rect));
    int* rect_icon = (int*)calloc((size_t)sprite_count, sizeof(int));
    int* rect_size = (int*)calloc((size_t)sprite_count, sizeof(int));
    int rect_count = 0;
    for (int index = 0; index < g_icon_count; index++) {
        if (!g_icons[index].used)
            continue;
        for (int size_index = 0; size_index < g_icons[index].size_count; size_index++) {
            stbrp_rect* rect = &rects[rect_count];
            rect->id = rect_count;
            rect->w = (stbrp_coord)(g_icons[index].width[size_index] + SPRITE_PADDING);
            rect->h = (stbrp_coord)(g_icons[index].height[size_index] + SPRITE_PADDING);
            rect_icon[rect_count] = index;
            rect_size[rect_count] = size_index;
            rect_count++;
        }
    }

    const int candidate_widths[] = { 128, 256, 512, 512, 1024, 1024, 2048, 2048, 4096 };
    const int candidate_heights[] = { 128, 256, 256, 512, 512, 1024, 1024, 2048, 4096 };
    int atlas_width = 0, atlas_height = 0;
    for (int candidate = 0; candidate < (int)(sizeof(candidate_widths) / sizeof(candidate_widths[0])); candidate++) {
        stbrp_context context;
        stbrp_node* nodes = (stbrp_node*)malloc(sizeof(stbrp_node) * (size_t)candidate_widths[candidate]);
        stbrp_init_target(&context, candidate_widths[candidate], candidate_heights[candidate], nodes, candidate_widths[candidate]);
        int packed_all = stbrp_pack_rects(&context, rects, rect_count);
        free(nodes);
        if (packed_all) {
            atlas_width = candidate_widths[candidate];
            atlas_height = candidate_heights[candidate];
            break;
        }
    }
    if (!atlas_width) {
        fprintf(stderr, "[icons] %d sprites do not fit any atlas size\n", rect_count);
        return 1;
    }

    unsigned char* atlas = (unsigned char*)calloc((size_t)atlas_width * atlas_height * 4, 1);
    for (int index = 0; index < rect_count; index++) {
        stbrp_rect* rect = &rects[index];
        Icon* icon = &g_icons[rect_icon[rect->id]];
        int size_index = rect_size[rect->id];
        int x = rect->x + SPRITE_PADDING / 2;
        int y = rect->y + SPRITE_PADDING / 2;
        icon->x[size_index] = x;
        icon->y[size_index] = y;
        for (int row = 0; row < icon->height[size_index]; row++) {
            for (int column = 0; column < icon->width[size_index]; column++) {
                unsigned char value = icon->coverage[size_index][row * icon->width[size_index] + column];
                unsigned char* texel = atlas + ((size_t)(y + row) * atlas_width + (x + column)) * 4;
                texel[0] = 255;
                texel[1] = 255;
                texel[2] = 255;
                texel[3] = value;
            }
        }
    }

    Buffer png = { 0 };
    if (!stbi_write_png_to_func(BufferWriteCallback, &png, atlas_width, atlas_height, 4, atlas, atlas_width * 4)) {
        fprintf(stderr, "[icons] png encode failed\n");
        return 1;
    }

    Buffer header = { 0 };
    BufferAppendFormat(&header, "// Generated by tools/icon_baker from vendor/icons/*.svg. Do not edit.\n");
    BufferAppendFormat(&header, "// Icons are Lucide (https://lucide.dev), ISC licensed, with a few brand marks from Simple Icons and Devicon;\n");
    BufferAppendFormat(&header, "// see vendor/icons/LICENSE-*.txt.\n");
    BufferAppendFormat(&header, "// Every vendored icon gets an IconId; only the ones referenced in src are in the atlas, so an\n");
    BufferAppendFormat(&header, "// unreferenced id draws nothing until you use it and rebuild.\n#pragma once\n\nnamespace pigeon {\n\n");
    BufferAppendFormat(&header, "enum IconId : u32 {\n    ICON_NONE = 0,\n");
    for (int index = 0; index < g_icon_count; index++)
        BufferAppendFormat(&header, "    %s,%s\n", g_icons[index].enum_name, g_icons[index].used ? " // baked" : "");
    BufferAppendFormat(&header, "    ICON_COUNT,\n};\n\n");
    BufferAppendFormat(&header, "#define PIGEON_ICON_ATLAS_WIDTH %d\n#define PIGEON_ICON_ATLAS_HEIGHT %d\n\n", atlas_width, atlas_height);
    BufferAppendFormat(&header, "// One baked sprite: its pixel rect inside the atlas and the size it was baked at, its height. shifted is 1 when its\n// glyph was drawn half a pixel right and down, so its one-pixel lines land on whole pixels.\nstruct IconSprite {\n    u16 x, y, width, height, size, shifted;\n};\n\n");
    BufferAppendFormat(&header, "static const char* icon_names[ICON_COUNT] = {\n    \"none\",\n");
    for (int index = 0; index < g_icon_count; index++)
        BufferAppendFormat(&header, "    \"%s\",\n", g_icons[index].name);
    BufferAppendFormat(&header, "};\n\n");
    BufferAppendFormat(&header, "// An icon's sprites are icon_sprite_list[icon_sprite_first[icon] .. icon_sprite_first[icon + 1]), smallest\n");
    BufferAppendFormat(&header, "// first. An icon that is not baked has none.\n");
    BufferAppendFormat(&header, "static const u32 icon_sprite_first[ICON_COUNT + 1] = {\n    0,\n");
    int listed = 0;
    for (int index = 0; index < g_icon_count; index++) {
        BufferAppendFormat(&header, "    %d,\n", listed);
        if (g_icons[index].used)
            listed += g_icons[index].size_count;
    }
    BufferAppendFormat(&header, "    %d,\n};\n\n", listed);
    BufferAppendFormat(&header, "static const IconSprite icon_sprite_list[%d] = {\n", listed > 0 ? listed : 1);
    for (int index = 0; index < g_icon_count; index++) {
        Icon* icon = &g_icons[index];
        for (int size_index = 0; icon->used && size_index < icon->size_count; size_index++)
            BufferAppendFormat(&header, "    { %d, %d, %d, %d, %d, %d }, // %s\n", icon->x[size_index], icon->y[size_index], icon->width[size_index], icon->height[size_index], icon->sizes[size_index], icon->shifted[size_index], icon->name);
    }
    BufferAppendFormat(&header, "};\n\n} // namespace pigeon\n");

    int png_written = WriteIfChanged(out_png, png.data, png.count);
    int header_written = WriteIfChanged(out_header, header.data, header.count);
    printf("[icons] %d vendored, %d used, %d sprites -> %dx%d atlas (%llu KB png)%s\n", g_icon_count, used_count, rect_count, atlas_width, atlas_height, (unsigned long long)(png.count / 1024), png_written || header_written ? "" : " [unchanged]");
    return 0;
}
