"""
Generates compile_commands.json, which tells the editor how to parse each file.

kraft is a unity build: kraft.cpp includes every other .cpp, so a file can use
anything included before it. An editor opens files one at a time, and would show
errors for all of that. So each file's entry force-includes (/FI) everything that
comes before it in the build.

Run it again after adding, moving or renaming a .cpp file, or changing the
defines or include folders in Build.bat.

Usage:
    python tools/generate_compile_commands.py [--console] [--release] [-o path]

    --console   Console app: no renderer, window or world files
    --release   Without the debug defines
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys

ROOT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KRAFT_SRC = os.path.join(ROOT_DIR, "kraft", "src")
KRAFT_VENDOR = os.path.join(ROOT_DIR, "kraft", "vendor")

# kraft.cpp leaves these out; an app that needs them includes them itself, after the platform layer
OPTIONAL_MODULES = ["net/kraft_net_includes.cpp", "media/kraft_media_includes.cpp"]

APPS = ["sample_app", "text_drawing", "tools/shader_compiler"]

PLATFORM = {"win32": "windows", "darwin": "macos"}.get(sys.platform, "linux")


def find_vulkan_sdk():
    vk = os.environ.get("VULKAN_SDK") or os.environ.get("VK_SDK_PATH")
    if vk:
        return vk
    base = "C:/VulkanSDK"
    if os.path.isdir(base):
        versions = sorted(os.listdir(base), reverse=True)
        if versions:
            return os.path.join(base, versions[0])
    return None


def find_compiler():
    """The full path, since the editor asks the compiler for its system headers and clang-cl usually isn't on PATH."""
    found = shutil.which("clang-cl")
    if found:
        return found
    vswhere = os.path.expandvars(r"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe")
    if os.path.isfile(vswhere):
        args = [vswhere, "-latest", "-prerelease", "-products", "*", "-property", "installationPath"]
        for install in subprocess.run(args, capture_output=True, text=True).stdout.splitlines():
            path = os.path.join(install, "VC", "Tools", "Llvm", "x64", "bin", "clang-cl.exe")
            if os.path.isfile(path):
                return path
    return "clang-cl.exe"


def condition_is_true(condition, defines):
    """Evaluates the #if conditions used around includes: defined(X), X, !, && and ||."""
    expression = re.sub(r"defined\s*\(\s*(\w+)\s*\)|(\w+)", lambda m: str((m[1] or m[2]) in defines), condition)
    expression = expression.replace("&&", " and ").replace("||", " or ").replace("!", " not ")
    return bool(eval(expression))


def find_include(name, including_file, include_dirs):
    candidates = [os.path.normpath(os.path.join(folder, name)) for folder in (os.path.dirname(including_file), *include_dirs)]
    return next((path for path in candidates if os.path.isfile(path)), None)


def add_source(path, include_dirs, order):
    """Adds a .cpp file to `order`, after the .cpp files it includes itself, as the Direct3D 11 ones do."""
    with open(path, encoding="utf-8") as f:
        for name in re.findall(r'^\s*#\s*include\s*[<"]([^>"]+\.cpp)[>"]', f.read(), re.MULTILINE):
            included = find_include(name, path, include_dirs)
            if included and included not in order:
                add_source(included, include_dirs, order)
    order.append(path)


def has_embed(path):
    with open(path, encoding="utf-8") as f:
        return re.search(r"^\s*#\s*embed\b", f.read(), re.MULTILINE) is not None


def unity_order(path, defines, include_dirs, order=None):
    """Lists the files `path` includes, in order, going into the *_includes.cpp files on the way."""
    order = [] if order is None else order
    # One entry per open #if: whether its current branch is active, and whether any branch has been
    branches = []

    with open(path, encoding="utf-8") as f:
        for line in f:
            line = re.sub(r"//.*", "", line).strip()
            if m := re.match(r"#\s*(if|ifdef|ifndef|elif)\b\s*(.*)", line):
                kind, condition = m.groups()
                condition = {"ifdef": f"defined({condition})", "ifndef": f"!defined({condition})"}.get(kind, condition)
                active = condition_is_true(condition, defines)
                if kind == "elif":
                    active = active and not branches[-1][1]
                    branches[-1] = (active, branches[-1][1] or active)
                else:
                    branches.append((active, active))
            elif re.match(r"#\s*else\b", line):
                branches[-1] = (not branches[-1][1], True)
            elif re.match(r"#\s*endif\b", line):
                branches.pop()
            elif all(active for active, _ in branches) and (m := re.match(r'#\s*include\s*[<"]([^>"]+)[>"]', line)):
                included = find_include(m[1], path, include_dirs)
                if included is None or included in order:
                    continue
                if not included.endswith(".cpp"):
                    order.append(included)
                elif included.startswith(KRAFT_VENDOR):
                    continue
                elif included.endswith("_includes.cpp"):
                    unity_order(included, defines, include_dirs, order)
                else:
                    add_source(included, include_dirs, order)

    return order


def unreached_files(reached):
    """The .cpp files under kraft/src that no include leads to, apart from those for other platforms."""
    other_platforms = {"windows", "linux", "macos", "d3d11", "metal"} - {PLATFORM}
    if PLATFORM == "windows":
        other_platforms.discard("d3d11")
    for folder, subfolders, files in os.walk(KRAFT_SRC):
        subfolders[:] = [s for s in subfolders if s not in other_platforms]
        for name in files:
            path = os.path.join(folder, name)
            if name.endswith(".cpp") and not name.endswith("_includes.cpp") and path not in reached:
                yield path


def build_compile_commands(is_gui, is_debug):
    # Keep these the same as Build.bat's
    defines = ["KRAFT_STATIC", "_ENABLE_EXTENDED_ALIGNED_STORAGE"]
    if is_gui:
        defines += ["KRAFT_GUI_APP", "KRAFT_RENDER2D", "VK_NO_PROTOTYPES", "IMGUI_IMPL_VULKAN_USE_VOLK", "IMGUI_DEFINE_MATH_OPERATORS", "GLFW_INCLUDE_NONE"]
    else:
        defines += ["KRAFT_CONSOLE_APP"]
    if PLATFORM == "windows":
        defines += ["_CRT_SECURE_NO_WARNINGS"]
    defines += ["_DEBUG"] if is_debug else ["NDEBUG"]

    include_dirs = [KRAFT_SRC, os.path.join(ROOT_DIR, "res"), KRAFT_VENDOR]
    include_dirs += [os.path.join(KRAFT_VENDOR, *folder.split("/")) for folder in ("ufbx/include", "imgui", "glad/include", "glfw/include", "entt/include")]
    vulkan_sdk = find_vulkan_sdk()
    if vulkan_sdk:
        include_dirs.append(os.path.join(vulkan_sdk, "Include"))

    # render2d's compiled shaders, which Build.bat puts here
    embed_dir = os.path.join(ROOT_DIR, "bin", "Debug" if is_debug else "Release", "render2d")

    flags = [f'"{find_compiler()}"', "--target=x86_64-pc-windows-msvc", "/EHsc"]
    flags += [f"/D{d}" for d in defines]
    flags += [f'/I"{d}"' for d in include_dirs]
    flags += [f'"/clang:--embed-dir={embed_dir}"']

    def entry(path, before=(), extra_flags=()):
        # VS Code's C++ extension only knows #embed in C++26
        standard = "/clang:-std=c++26" if has_embed(path) else "/std:c++20"
        forced = [f'/FI"{b}"' for b in before]
        return {"directory": ROOT_DIR, "command": " ".join([*flags, standard, *extra_flags, *forced, "/c", f'"{path}"']), "file": path}

    known = {*defines, f"KRAFT_PLATFORM_{PLATFORM.upper()}"}
    kraft_cpp = os.path.join(KRAFT_SRC, "kraft.cpp")
    order = unity_order(kraft_cpp, known, include_dirs)
    entries = [entry(kraft_cpp)]
    entries += [entry(path, order[:i]) for i, path in enumerate(order) if path.endswith(".cpp")]

    base_dirs = tuple(os.path.join(KRAFT_SRC, folder) + os.sep for folder in ("core", "containers", "platform"))
    # kraft_platform_includes.h includes Windows.h, which brings in the old winsock without this, and that clashes with winsock2
    module_flags = ["/DWIN32_LEAN_AND_MEAN"] if PLATFORM == "windows" else []
    for module in OPTIONAL_MODULES:
        before = [path for path in order if path.startswith(base_dirs)]
        for path in unity_order(os.path.join(KRAFT_SRC, *module.split("/")), known, include_dirs):
            if path.endswith(".cpp"):
                entries.append(entry(path, before, module_flags))
            # Apps compile the shaders these embed, so the files after them would fail on the missing shaders
            if not has_embed(path):
                before.append(path)

    for path in unreached_files({e["file"] for e in entries}):
        print(f"Not part of any build, left out: {os.path.relpath(path, ROOT_DIR)}")

    if is_gui:
        for app in APPS:
            app_dir = os.path.join(ROOT_DIR, *app.split("/"))
            entries.append(entry(os.path.join(app_dir, "src", "main.cpp"), extra_flags=[f'/I"{os.path.join(app_dir, "src")}"', f'/I"{app_dir}"']))

    return entries


def main():
    parser = argparse.ArgumentParser(description="Generate compile_commands.json for kraft's unity build")
    parser.add_argument("--console", action="store_true", help="Console app: no renderer, window or world files")
    parser.add_argument("--release", action="store_true", help="Without the debug defines")
    parser.add_argument("-o", "--output", default=os.path.join(ROOT_DIR, "compile_commands.json"), help="Output path (default: <root>/compile_commands.json)")
    args = parser.parse_args()

    entries = build_compile_commands(not args.console, not args.release)
    with open(args.output, "w") as f:
        json.dump(entries, f, indent=2)

    print(f"Generated {args.output} with {len(entries)} entries")


if __name__ == "__main__":
    main()
