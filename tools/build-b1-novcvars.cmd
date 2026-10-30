@echo off
REM MacFolder build script for shells where vcvars64.bat cannot work.
REM
REM WHY THIS EXISTS (measured 2026-10-30):
REM   vcvars64.bat exits 0 while leaving WindowsSdkDir/INCLUDE empty when security
REM   policy blocks reg.exe (vsdevcmd resolves the Windows SDK through reg.exe).
REM   build-b1.cmd now fails fast in that case (exit 10) instead of printing [OK].
REM   This script supplies INCLUDE/LIB/PATH itself and sets MF_SKIP_VCVARS=1.
REM
REM It locates the toolchain by directory enumeration (no registry, no reg.exe):
REM   * VS install path  -> vswhere.exe
REM   * MSVC toolset     -> newest folder under <VS>\VC\Tools\MSVC
REM   * Windows SDK      -> newest folder under <Windows Kits>\10\Include
REM
REM ASCII-only and CRLF (same reason as build-b1.cmd WARNING 1).
setlocal enabledelayedexpansion
cd /d "%~dp0.."

set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if not exist "%VSWHERE%" (
  echo [FAIL] vswhere.exe not found: "%VSWHERE%"
  echo        install the "Desktop development with C++" workload, or set the
  echo        toolchain paths by hand and run: set MF_SKIP_VCVARS=1 ^&^& tools\build-b1.cmd
  exit /b 3
)

set VSPATH=
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSPATH=%%i
if not defined VSPATH (
  echo [FAIL] vswhere could not find a VS installation with the C++ toolset
  exit /b 3
)

REM Newest MSVC toolset (dir /o-n = name descending; version strings sort correctly)
set MSVC=
for /f "delims=" %%i in ('dir /b /ad /o-n "%VSPATH%\VC\Tools\MSVC" 2^>nul') do if not defined MSVC set MSVC=%VSPATH%\VC\Tools\MSVC\%%i
if not defined MSVC (
  echo [FAIL] no MSVC toolset under "%VSPATH%\VC\Tools\MSVC"
  exit /b 3
)

set SDKROOT=%ProgramFiles(x86)%\Windows Kits\10
set SDKVER=
for /f "delims=" %%i in ('dir /b /ad /o-n "%SDKROOT%\Include" 2^>nul') do if not defined SDKVER set SDKVER=%%i
if not defined SDKVER (
  echo [FAIL] no Windows SDK under "%SDKROOT%\Include"
  exit /b 3
)

echo [env] VS      = %VSPATH%
echo [env] MSVC    = %MSVC%
echo [env] SDK     = %SDKROOT%\Include\%SDKVER%

set INCLUDE=%MSVC%\include;%SDKROOT%\Include\%SDKVER%\ucrt;%SDKROOT%\Include\%SDKVER%\um;%SDKROOT%\Include\%SDKVER%\shared;%SDKROOT%\Include\%SDKVER%\winrt
set LIB=%MSVC%\lib\x64;%SDKROOT%\Lib\%SDKVER%\ucrt\x64;%SDKROOT%\Lib\%SDKVER%\um\x64
set PATH=%MSVC%\bin\Hostx64\x64;%SDKROOT%\bin\%SDKVER%\x64;%PATH%
REM Ninja 由 VS 自带。**必须显式加进 PATH** —— 依赖 build 目录里已有的 cache
REM 是行不通的：cache 一旦不存在（新克隆 / rm -rf build），CMake 会报
REM "unable to find a build program corresponding to Ninja"。
set NINJA_DIR=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja
if exist "%NINJA_DIR%\ninja.exe" set PATH=%NINJA_DIR%;%PATH%
set MF_SKIP_VCVARS=1

call "%~dp0build-b1.cmd" %*
exit /b %errorlevel%
