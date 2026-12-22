@echo off
setlocal enabledelayedexpansion

set build_type=%1
if "%build_type%"=="" set build_type=Debug

:: A folder of .kfx files or one .kfx file
:: A path from the current directory, which may be a full path, or else a path inside kraft (text_drawing\res\shaders)
set "shaders=%~2"
if "%shaders%"=="" goto :usage

:: Strip trailing slashes: a \ before the closing " makes the CRT read \" as a literal quote and corrupts argv
:strip_slash
if "!shaders:~-1!"=="\" set "shaders=!shaders:~0,-1!" & goto :strip_slash
if "!shaders:~-1!"=="/" set "shaders=!shaders:~0,-1!" & goto :strip_slash
if "%shaders%"=="" goto :usage

set root=%~dp0
set compiler_exe=%root%bin\%build_type%\shader_compiler.exe

if not exist "%shaders%" if exist "%root%%shaders%" set "shaders=%root%%shaders%"
for %%i in ("%shaders%") do set "shaders=%%~fi"
if not exist "%shaders%" goto :not_found

echo Building shader compiler [%build_type%]...
call "%root%tools\shader_compiler\Build.bat" %build_type%
if %ERRORLEVEL% neq 0 exit /b 1

echo.
echo Compiling shaders in %shaders%...
"%compiler_exe%" "%shaders%"
if %ERRORLEVEL% neq 0 (
    echo Shader compilation failed.
    exit /b 1
)

echo Done.
exit /b 0

:usage
echo Usage: BuildShaders.bat [Debug^|Release] ^<shaders^>
echo   shaders: a folder of .kfx files or one .kfx file, from the current directory or else inside kraft
echo Example: BuildShaders.bat Debug text_drawing\res\shaders
echo Example: BuildShaders.bat Debug C:\path\to\app\res\shaders
exit /b 1

:not_found
echo ERROR: "%shaders%" not found
exit /b 1
