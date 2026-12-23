@echo off
setlocal enabledelayedexpansion

set build_type=%1
if "%build_type%"=="" set build_type=Debug

:: Target: the name of an app folder inside kraft (e.g. sample_app), or a path
:: to an app folder anywhere (e.g. ..\kraft_projects\tower_defense).
set target=%~2
if "%target%"=="" set target=sample_app

:: ---- Paths ----
set root=%~dp0
set kraft_src=%root%kraft\src
set kraft_vendor=%root%kraft\vendor
set out_dir=%root%bin\%build_type%

:: Resolve the app folder: a kraft-relative name first, else a path from the
:: current directory. The folder's name names the .obj and .exe.
set "app_dir=%target%"
if exist "%root%%target%\src\main.cpp" set "app_dir=%root%%target%"
for %%i in ("%app_dir%\.") do set "app_dir=%%~fi"
for %%i in ("%app_dir%") do set "app_name=%%~nxi"
if not exist "%app_dir%\src\main.cpp" goto :no_app

echo Building %app_name% [%build_type%]

if not exist "%out_dir%" mkdir "%out_dir%"

:: ---- Compiler ----
:: clang-cl must be on PATH. If it isn't, locate the newest Visual Studio with
:: vswhere and run its vcvarsall. Don't hardcode a VS version/edition path here:
:: upgrading VS (e.g. 2022 -> 2026) moves it and silently breaks this script.
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
where clang-cl >nul 2>&1
if %ERRORLEVEL% neq 0 if "%DevEnvDir%"=="" if exist "%vswhere%" (
    for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -prerelease -products * -property installationPath`) do (
        if exist "%%i\VC\Auxiliary\Build\vcvarsall.bat" call "%%i\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul 2>&1
    )
)

where clang-cl >nul 2>&1
if %ERRORLEVEL% neq 0 (
    echo ERROR: clang-cl not found on PATH, and no Visual Studio C++ toolchain was located.
    echo        Install the "C++ Clang tools for Windows" VS component, or put LLVM\bin on PATH.
    exit /b 1
)

set cc=clang-cl
set vulkan_inc=%VULKAN_SDK%\Include

:: ---- Common flags ----
set arch=--target=x86_64-pc-windows-msvc
set std=/std:c++20 /EHsc
set warnings=/W3

set includes=^
 /I"%kraft_src%"^
 /I"%root%res"^
 /I"%kraft_vendor%"^
 /I"%kraft_vendor%\ufbx\include"^
 /I"%kraft_vendor%\imgui"^
 /I"%kraft_vendor%\glad\include"^
 /I"%kraft_vendor%\glfw\include"^
 /I"%kraft_vendor%\entt\include"^
 /I"%vulkan_inc%"

set defines=^
 /DKRAFT_STATIC^
 /DKRAFT_GUI_APP^
 /DKRAFT_RENDER2D^
 /DVK_NO_PROTOTYPES^
 /DIMGUI_IMPL_VULKAN_USE_VOLK^
 /DIMGUI_DEFINE_MATH_OPERATORS^
 /DGLFW_INCLUDE_NONE^
 /D_ENABLE_EXTENDED_ALIGNED_STORAGE^
 /D_CRT_SECURE_NO_WARNINGS

:: CRT: match CMake/MSBuild defaults so Build.bat and the VS CMake build can
:: share bin\<config>\ without ABI mismatches on kraft.lib.
::   /MDd  → dynamic Debug CRT, _ITERATOR_DEBUG_LEVEL=2  (matches MSBuild Debug)
::   /MD   → dynamic Release CRT, _ITERATOR_DEBUG_LEVEL=0 (matches MSBuild Release)
:: Trade-off: produced .exe depends on vcruntime140(d).dll / msvcp140(d).dll at
:: runtime, so portable distribution would need them shipped or LICENSE-statically.
if /I "%build_type%"=="Debug" (
    set opt=/Od /Zi /MDd
    set link_flags=/DEBUG
) else (
    set opt=/O2 /DNDEBUG /MD -flto-visibility-public-std
    set link_flags=/OPT:REF /OPT:ICF
)

set common_flags=%arch% %std% %warnings% %includes% %defines% %opt%

set /a t_build_start=%time:~0,2%*3600+1%time:~3,2%*60+1%time:~6,2%-366
for /f "tokens=2 delims=." %%a in ("%time%") do set t_build_start_cs=%%a

:: ---- Shaders ----
:: Compiles the .kfx files in this app's res\shaders only; each .bkfx is written next to its .kfx
:: The shader compiler is built only when it's missing
:: After changing the compiler, rebuild it with tools\shader_compiler\Build.bat
set shader_compiler=%out_dir%\shader_compiler.exe
if not exist "%app_dir%\res\shaders\" goto :no_shaders
call :timer_start
echo [1/5] Compiling %app_name% shaders...
if exist "%shader_compiler%" goto :have_shader_compiler
call "%root%tools\shader_compiler\Build.bat" %build_type%
if %ERRORLEVEL% neq 0 goto :error
:have_shader_compiler
"%shader_compiler%" "%app_dir%\res\shaders"
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "shaders"
goto :shaders_done
:no_shaders
echo [1/5] No shaders in %app_name%\res\shaders
:shaders_done

:: ---- render2d's shaders ----
:: render2d, kraft's 2D renderer, is compiled into kraft.cpp (KRAFT_RENDER2D), and takes its shaders in with #embed from %out_dir%\render2d
:: glslc comes with the Vulkan SDK; fxc comes with the Windows SDK, which vcvars puts on PATH
call :timer_start
echo [2/5] Compiling render2d shaders...
set "render2d_shaders=%out_dir%\render2d\shaders"
if not exist "%render2d_shaders%" mkdir "%render2d_shaders%"
set "fxc=fxc"
where fxc >nul 2>&1
if %ERRORLEVEL% neq 0 call :find_fxc
"%VULKAN_SDK%\Bin\glslc.exe" "%kraft_src%\render2d\shaders\quad.vert" -o "%render2d_shaders%\quad.vert.spv"
if %ERRORLEVEL% neq 0 goto :error
"%VULKAN_SDK%\Bin\glslc.exe" "%kraft_src%\render2d\shaders\quad.frag" -o "%render2d_shaders%\quad.frag.spv"
if %ERRORLEVEL% neq 0 goto :error
"%fxc%" /nologo /O3 /T vs_4_0 /E VertexMain /Fo "%render2d_shaders%\quad_vs.dxbc" "%kraft_src%\render2d\shaders\quad.hlsl" >nul
if %ERRORLEVEL% neq 0 goto :error
"%fxc%" /nologo /O3 /T ps_4_0 /E PixelMain /Fo "%render2d_shaders%\quad_ps.dxbc" "%kraft_src%\render2d\shaders\quad.hlsl" >nul
if %ERRORLEVEL% neq 0 goto :error
"%fxc%" /nologo /O3 /T ps_4_0 /E CoveragePixelMain /Fo "%render2d_shaders%\quad_coverage_ps.dxbc" "%kraft_src%\render2d\shaders\quad.hlsl" >nul
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "render2d shaders"

:: ---- Compile ----
call :timer_start
echo [3/5] Compiling kraft.cpp...
%cc% %common_flags% "/clang:--embed-dir=%out_dir%\render2d" /c "%kraft_src%\kraft.cpp" /Fo"%out_dir%\kraft.obj" /Fd"%out_dir%\kraft.pdb"
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "kraft.cpp"

call :timer_start
echo [4/5] Compiling %app_name%/src/main.cpp...
%cc% %common_flags% /I"%app_dir%\src" /c "%app_dir%\src\main.cpp" /Fo"%out_dir%\%app_name%.obj" /Fd"%out_dir%\%app_name%.pdb"
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "%app_name%/src/main.cpp"

call :timer_start
echo [5/5] Compiling ufbx.c...
%cc% %arch% /c /I"%kraft_vendor%\ufbx\include\ufbx" "%kraft_vendor%\ufbx\src\ufbx.c" /Fo"%out_dir%\ufbx.obj"
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "ufbx.c"

:: ---- Create kraft.lib ----
call :timer_start
echo Creating kraft.lib...
llvm-lib /OUT:"%out_dir%\kraft.lib" "%out_dir%\kraft.obj" "%out_dir%\ufbx.obj"
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "kraft.lib"

:: ---- Link ----
call :timer_start
echo Linking %app_name%.exe...

set glfw_lib=%kraft_vendor%\prebuilt\glfw\windows-clang-msvc-x64-debug\glfw3.lib
if /I "%build_type%"=="Release" (
    set glfw_lib=%kraft_vendor%\prebuilt\glfw\windows-clang-msvc-x64-release\glfw3.lib
)

:: CRT import libs (msvcrt[d].lib, ucrt[d].lib, vcruntime[d].lib) are
:: auto-defaulted by clang-cl from /MD or /MDd. Listing them explicitly here
:: would conflict with the debug variants in /MDd builds.
:: d3d11 and dxgi are for render2d's Direct3D 11 backend
set system_libs=user32.lib gdi32.lib shell32.lib kernel32.lib ole32.lib d3d11.lib dxgi.lib

lld-link /OUT:"%out_dir%\%app_name%.exe"^
 "%out_dir%\%app_name%.obj"^
 "%out_dir%\kraft.lib"^
 "%glfw_lib%"^
 %system_libs%^
 %link_flags% /SUBSYSTEM:CONSOLE
if %ERRORLEVEL% neq 0 goto :error
call :timer_end "link"

:: ---- Symlink resources ----
if exist "%out_dir%\res" rmdir /S /Q "%out_dir%\res" >nul 2>&1
mklink /J "%out_dir%\res" "%app_dir%\res" >nul 2>&1

:: Total time
set /a t_build_end=%time:~0,2%*3600+1%time:~3,2%*60+1%time:~6,2%-366
for /f "tokens=2 delims=." %%a in ("%time%") do set t_build_end_cs=%%a
set /a t_total_s=t_build_end-t_build_start
set /a t_total_cs=t_build_end_cs-t_build_start_cs
if !t_total_cs! lss 0 (
    set /a t_total_s-=1
    set /a t_total_cs+=100
)
if !t_total_cs! lss 10 set t_total_cs=0!t_total_cs!

echo.
echo Build successful: %out_dir%\%app_name%.exe
echo Total: %t_total_s%.%t_total_cs%s
goto :end

:no_app
echo ERROR: "%app_dir%" is not an app folder (expected src\main.cpp inside it).
exit /b 1

:error
echo.
echo Build FAILED.
exit /b 1

:find_fxc
:: The newest Windows SDK's fxc, for when vcvars didn't run because clang-cl was already on PATH
pushd "%ProgramFiles(x86)%\Windows Kits\10\bin"
for /f "delims=" %%v in ('dir /b /ad /o-n 10.* 2^>nul') do (
    if "!fxc!"=="fxc" if exist "%%v\x64\fxc.exe" set "fxc=!CD!\%%v\x64\fxc.exe"
)
popd
exit /b

:timer_start
set /a t_start=%time:~0,2%*3600+1%time:~3,2%*60+1%time:~6,2%-366
for /f "tokens=2 delims=." %%a in ("%time%") do set t_start_cs=%%a
exit /b

:timer_end
set /a t_end=%time:~0,2%*3600+1%time:~3,2%*60+1%time:~6,2%-366
for /f "tokens=2 delims=." %%a in ("%time%") do set t_end_cs=%%a
set /a t_elapsed_s=t_end-t_start
set /a t_elapsed_cs=t_end_cs-t_start_cs
if !t_elapsed_cs! lss 0 (
    set /a t_elapsed_s-=1
    set /a t_elapsed_cs+=100
)
if !t_elapsed_cs! lss 10 set t_elapsed_cs=0!t_elapsed_cs!
echo   %~1: %t_elapsed_s%.%t_elapsed_cs%s
exit /b

:end
endlocal
