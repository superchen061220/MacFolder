@echo off
REM MacFolder build script -- configure + build inside the MSVC environment.
REM
REM Usage: tools\build-b1.cmd [Release|Debug|slim]
REM   (default)     default build    -> build\      with probes (gates need this)
REM   Release/Debug same as above, explicit configuration
REM   slim          release, no probes -> build-slim\ (MF_WITH_PROBES=OFF, see KI-272)
REM   May be run from any working directory.
REM
REM ONE ENTRY POINT (2026-10-30, KI-274):
REM   This script used to be two -- `build-b1.cmd` (vcvars) and `build-b1-novcvars.cmd`
REM   (manual environment). You had to remember which one to run, and the manual one
REM   silently required an already-configured build directory (it did not put Ninja on
REM   PATH, so a fresh clone failed). Now there is one script: it tries vcvars, runs a
REM   toolchain smoke test, and falls back to a vswhere-based probe if vcvars is
REM   unusable. `MF_SKIP_VCVARS=1` still forces the probe path.
REM
REM WARNING 1: THIS FILE MUST STAY ASCII-ONLY AND CRLF.
REM   ASCII-only: measured 2026-10-13, cmd parses batch text under the OEM code page (936)
REM   when launched without an inherited console (Start-Process), so non-ASCII comments get
REM   misparsed and cmd writes bogus "not recognized" lines to stderr on every build.
REM
REM WARNING 2: DO NOT USE `if errorlevel N` FOR THESE CHECKS (KI-074, measured 2026-10-13).
REM   `if errorlevel N` means "errorlevel >= N", and a failing toolchain can leave a NEGATIVE
REM   errorlevel (measured: -1, i.e. 0xFFFFFFFF) -- and -1 >= 1 is FALSE. Effect: with a
REM   genuinely failed build (ninja exit 2, cmake --build exit 2) the old script still printed
REM   "[OK] build succeeded" and exited 0 -- a build gate reporting success on a failed build.
REM   Fix: capture %errorlevel% into a variable IMMEDIATELY, compare it as a string, and keep
REM   an artifact fallback (the exe must exist and be plausibly sized).
setlocal
REM Make the script independent of the caller's working directory (paths below are repo-relative)
cd /d "%~dp0.."

REM ---- mode ---------------------------------------------------------------------
set MODE=%~1
set MF_PRESET=dev
set MF_PROBES=ON
if /i "%MODE%"=="slim" goto :mode_slim
set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release
set BUILD_DIR=%MF_BUILD_DIR%
if "%BUILD_DIR%"=="" set BUILD_DIR=build
goto :mode_done
:mode_slim
set MF_PRESET=release
set MF_PROBES=OFF
set CONFIG=Release
set BUILD_DIR=%MF_BUILD_DIR%
if "%BUILD_DIR%"=="" set BUILD_DIR=build-slim
:mode_done
set EXE=%BUILD_DIR%\bin\MacFolder.exe
echo [env] mode: %BUILD_DIR% (%CONFIG%) %MF_CMAKE_ARGS%

if not defined VSWHERE set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if not defined VSROOT if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSROOT=%%i
)
if not defined VSROOT set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community

set VCVARS=%VSROOT%\VC\Auxiliary\Build\vcvars64.bat
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
if not exist "%CMAKE%" (
  set CMAKE=
  for /f "delims=" %%i in ('where cmake.exe 2^>nul') do if not defined CMAKE set CMAKE=%%i
)
set NINJA=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe
if not exist "%NINJA%" (
  set NINJA=
  for /f "delims=" %%i in ('where ninja.exe 2^>nul') do if not defined NINJA set NINJA=%%i
)

if not defined CMAKE goto :no_cmake
if not exist "%CMAKE%" goto :no_cmake
if not defined NINJA goto :no_ninja
if not exist "%NINJA%" goto :no_ninja
goto :tools_found

:no_cmake
echo [FAIL] cmake not found ^(VSROOT=%VSROOT%^)
exit /b 3

:no_ninja
echo [FAIL] ninja not found ^(VSROOT=%VSROOT%^)
exit /b 3

:tools_found
for %%I in ("%NINJA%") do set NINJA_DIR=%%~dpI

REM ---- stage 1: vcvars (skippable) -----------------------------------------------
REM   goto is used instead of an if/else block on purpose: %errorlevel% inside a
REM   parenthesised block is expanded at parse time.
if "%MF_SKIP_VCVARS%"=="1" (
  echo [env] vcvars skipped ^(MF_SKIP_VCVARS=1^) -- using the caller's INCLUDE/LIB/PATH
  goto :env_check
)
if not exist "%VCVARS%" (
  echo [env] vcvars64.bat not found: %VCVARS% -- falling back to vswhere probe
  goto :fallback_env
)
call "%VCVARS%" >nul 2>&1
set VC_RC=%errorlevel%
if not "%VC_RC%"=="0" (
  echo [env] vcvars64.bat failed rc=%VC_RC% -- falling back to vswhere probe
  goto :fallback_env
)

REM ---- toolchain smoke test ------------------------------------------------------
REM   MEASURED (2026-10-30): vcvars64.bat exits 0 while leaving WindowsSdkDir/INCLUDE
REM   empty. vsdevcmd resolves the Windows SDK through reg.exe; when security policy
REM   blocks reg.exe the lookup fails SILENTLY. Consequence: this script printed
REM   "[OK] build succeeded" whenever ninja had nothing to rebuild, and only failed
REM   later -- inside a compile -- with "C1083: cannot open windows.h".
REM   A two-line cl invocation is the only check that answers "can this shell build
REM   at all"; it costs ~0.3s and runs on every invocation, not just on real work.
:env_check
call :smoke_test
if "%SMOKE_RC%"=="0" goto :env_ok
echo [env] vcvars reported success but the toolchain is unusable ^(cl rc=%SMOKE_RC%^)
goto :fallback_env

REM ---- stage 2: fallback probe (vswhere + newest MSVC/SDK by directory listing) ---
REM   Used when vcvars fails, or when it "succeeds" without setting the SDK paths.
REM   No registry access: reg.exe may be blocked by security policy (that is exactly
REM   what breaks vsdevcmd). Ninja MUST be added to PATH here -- relying on an existing
REM   build cache is not enough (KI-274: a fresh clone failed with "unable to find a
REM   build program corresponding to Ninja").
:fallback_env
if not defined VSWHERE set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if not exist "%VSWHERE%" (
  echo [FAIL] vswhere.exe not found: "%VSWHERE%"
  echo        install the "Desktop development with C++" workload, or export
  echo        INCLUDE/LIB/PATH yourself and re-run with MF_SKIP_VCVARS=1.
  exit /b 3
)
set VSPATH=
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSPATH=%%i
if not defined VSPATH (
  echo [FAIL] vswhere could not find a VS installation with the C++ toolset
  exit /b 3
)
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
echo [env] probe: MSVC=%MSVC%
echo [env] probe: SDK=%SDKROOT%\Include\%SDKVER%
set INCLUDE=%MSVC%\include;%SDKROOT%\Include\%SDKVER%\ucrt;%SDKROOT%\Include\%SDKVER%\um;%SDKROOT%\Include\%SDKVER%\shared;%SDKROOT%\Include\%SDKVER%\winrt
set LIB=%MSVC%\lib\x64;%SDKROOT%\Lib\%SDKVER%\ucrt\x64;%SDKROOT%\Lib\%SDKVER%\um\x64
set PATH=%MSVC%\bin\Hostx64\x64;%SDKROOT%\bin\%SDKVER%\x64;%NINJA_DIR%;%PATH%
call :smoke_test
if not "%SMOKE_RC%"=="0" goto :toolchain_dead
echo [env] probe OK

:env_ok
set PATH=%NINJA_DIR%;%PATH%
echo [0/3] toolchain ready

echo [1/3] configure
"%CMAKE%" --preset %MF_PRESET% -B "%BUILD_DIR%" -DCMAKE_BUILD_TYPE=%CONFIG% %MF_CMAKE_ARGS% -DMF_WITH_PROBES=%MF_PROBES%
set CFG_RC=%errorlevel%
if not "%CFG_RC%"=="0" (
  echo [FAIL] configure failed rc=%CFG_RC%
  exit /b 5
)

echo [2/3] build
"%CMAKE%" --build %BUILD_DIR% --config %CONFIG%
set BUILD_RC=%errorlevel%
if not "%BUILD_RC%"=="0" (
  echo [FAIL] build failed rc=%BUILD_RC%
  exit /b 6
)

REM Artifact fallback: even if every exit code lied, a missing or tiny exe means no real build.
if not exist "%EXE%" (
  echo [FAIL] build reported success but %EXE% is missing
  exit /b 7
)
for %%F in ("%EXE%") do if %%~zF LSS 65536 (
  echo [FAIL] %EXE% is suspiciously small: %%~zF bytes
  exit /b 7
)

REM --- D53 (2026-10-16): dependency self-check -----------------------------------------
REM   MEASURED: in a stale build dir Ninja had recorded "#deps 0" for ALL 30 objects, so
REM   editing a HEADER never triggered a recompile (touch src\ui\Animator.h, then build =>
REM   "ninja: no work to do"), while .cpp edits DID rebuild. A gate could then pass against
REM   a binary that does NOT contain the header change -- a silent stale-binary hazard.
REM   MEASURED REPAIR: let this script reconfigure (step 1/3 does) AND do a FULL recompile once:
REM       ninja -C build -t clean   &&   tools\build-b1.cmd
REM   After that every object records its project headers (measured: 30/30 with #deps >= 1)
REM   and this check passes. If it ever fails again, do NOT trust the build.
"%NINJA%" -C %BUILD_DIR% -t deps > "%TEMP%\mf-deps.txt" 2>&1
set DEP_RC=%errorlevel%
if not "%DEP_RC%"=="0" (
  echo [FAIL] ninja -t deps failed rc=%DEP_RC%
  exit /b 8
)
findstr /L /C:".obj: #deps 0," "%TEMP%\mf-deps.txt" >nul
set ZERO_RC=%errorlevel%
if "%ZERO_RC%"=="0" (
  echo [FAIL] header dependency tracking is DEAD -- objects recording "#deps 0":
  findstr /L /C:".obj: #deps 0," "%TEMP%\mf-deps.txt"
  echo        effect: editing a header would NOT rebuild those objects ^(stale binary^)
  echo        repair: ninja -C %BUILD_DIR% -t clean  ^&^&  tools\build-b1.cmd
  exit /b 9
)
echo [3/3] dependency self-check OK

echo [OK] build succeeded: %EXE%
exit /b 0

REM ============================================================================
REM  subroutines (never fall through -- see the goto above)
REM ============================================================================

:smoke_test
set SMOKE_SRC=%TEMP%\mf-toolchain-smoke.cpp
set SMOKE_OBJ=%TEMP%\mf-toolchain-smoke.obj
> "%SMOKE_SRC%" echo #include ^<windows.h^>
>> "%SMOKE_SRC%" echo int main() { return (int)sizeof(HWND); }
cl /nologo /c /Fo"%SMOKE_OBJ%" "%SMOKE_SRC%" >nul 2>&1
set SMOKE_RC=%errorlevel%
del "%SMOKE_SRC%" "%SMOKE_OBJ%" >nul 2>&1
exit /b 0

:toolchain_dead
echo [FAIL] toolchain smoke test failed ^(cl rc=%SMOKE_RC%^): cannot compile ^<windows.h^>
echo        Both vcvars and the vswhere probe are unusable.
echo        cause: the Windows SDK is resolved through reg.exe; a policy that
echo               blocks reg.exe leaves WindowsSdkDir/INCLUDE empty.
echo        fix A: allow reg.exe in Security Center - Command Security.
echo        fix B: export INCLUDE/LIB/PATH yourself, then re-run with
echo               set MF_SKIP_VCVARS=1 ^&^& tools\build-b1.cmd
exit /b 10
