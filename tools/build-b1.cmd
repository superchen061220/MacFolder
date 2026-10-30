@echo off
REM MacFolder build script -- configure + build inside the MSVC environment.
REM Usage: tools\build-b1.cmd [Release|Debug]   (may be run from any working directory)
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

set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release

set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set VCVARS=%VSROOT%\VC\Auxiliary\Build\vcvars64.bat
REM 构建目录可换（KI-272 的瘦身构建用 build-slim，与默认 build 并存）。
REM   默认值不变 ⇒ 既有用法与产物路径逐字节不变。
set BUILD_DIR=%MF_BUILD_DIR%
if "%BUILD_DIR%"=="" set BUILD_DIR=build
set EXE=%BUILD_DIR%\bin\MacFolder.exe

if not exist "%CMAKE%" (
  echo [FAIL] cmake not found: %CMAKE%
  exit /b 3
)
if not exist "%VCVARS%" (
  echo [FAIL] vcvars64.bat not found: %VCVARS%
  exit /b 3
)

REM MF_SKIP_VCVARS=1: caller already exported INCLUDE/LIB/PATH (CI, or a shell where
REM   reg.exe is blocked). Formalised 2026-10-30 -- it used to be folklore recorded
REM   only in known-issues. goto is used instead of an if/else block on purpose:
REM   %errorlevel% inside a parenthesised block is expanded at parse time.
if "%MF_SKIP_VCVARS%"=="1" goto :skip_vcvars
call "%VCVARS%" >nul 2>&1
set VC_RC=%errorlevel%
if not "%VC_RC%"=="0" (
  echo [FAIL] vcvars64.bat failed rc=%VC_RC%
  exit /b 4
)
goto :vcvars_done
:skip_vcvars
echo [0/3] vcvars skipped ^(MF_SKIP_VCVARS=1^) -- using the caller's INCLUDE/LIB/PATH
:vcvars_done

REM --- A1 (2026-10-30): toolchain smoke test -------------------------------------
REM   MEASURED (2026-10-30): vcvars64.bat exits 0 while leaving WindowsSdkDir/INCLUDE
REM   empty. vsdevcmd resolves the Windows SDK through reg.exe; when security policy
REM   blocks reg.exe the lookup fails SILENTLY. Consequence: this script printed
REM   "[OK] build succeeded" whenever ninja had nothing to rebuild, and only failed
REM   later -- inside a compile -- with "C1083: cannot open windows.h".
REM   A two-line cl invocation is the only check that answers "can this shell build
REM   at all"; it costs ~0.3s and runs on every invocation, not just on real work.
set SMOKE_SRC=%TEMP%\mf-toolchain-smoke.cpp
set SMOKE_OBJ=%TEMP%\mf-toolchain-smoke.obj
> "%SMOKE_SRC%" echo #include ^<windows.h^>
>> "%SMOKE_SRC%" echo int main() { return (int)sizeof(HWND); }
cl /nologo /c /Fo"%SMOKE_OBJ%" "%SMOKE_SRC%" >nul 2>&1
set SMOKE_RC=%errorlevel%
del "%SMOKE_SRC%" "%SMOKE_OBJ%" >nul 2>&1
if not "%SMOKE_RC%"=="0" (
  echo [FAIL] toolchain smoke test failed ^(cl rc=%SMOKE_RC%^): cannot compile ^<windows.h^>
  echo        cause: vcvars64.bat returned 0 but no SDK paths are present.
  echo               vsdevcmd resolves the Windows SDK via reg.exe; a policy that
  echo               blocks reg.exe leaves WindowsSdkDir/INCLUDE empty.
  echo        fix A: allow reg.exe in Security Center - Command Security.
  echo        fix B: export INCLUDE/LIB/PATH yourself, then re-run with
  echo               set MF_SKIP_VCVARS=1 ^&^& tools\build-b1.cmd
  exit /b 10
)
echo [0/3] toolchain smoke test OK

echo [1/3] configure
"%CMAKE%" -S . -B %BUILD_DIR% -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% -DCMAKE_EXPORT_COMPILE_COMMANDS=ON %MF_CMAKE_ARGS%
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
REM   "ninja: no work to do"), while .cpp edits DID rebuild. A gate could then pass against a
REM   binary that does NOT contain the header change -- a silent stale-binary hazard.
REM   MEASURED REPAIR: let this script reconfigure (step 1/3 does) AND do a FULL recompile once:
REM       ninja -C build -t clean   &&   tools\build-b1.cmd
REM   After that every object records its project headers (measured: 30/30 with #deps >= 1)
REM   and this check passes. If it ever fails again, do NOT trust the build.
set NINJA=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe
if not exist "%NINJA%" (
  echo [FAIL] ninja not found for dependency self-check: %NINJA%
  exit /b 8
)
"%NINJA%" -C %BUILD_DIR% -t deps > "%TEMP%\mf-deps.txt" 2>&1
set DEP_RC=%errorlevel%
if not "%DEP_RC%"=="0" (
  echo [FAIL] ninja -t deps failed rc=%DEP_RC%
  exit /b 8
)
findstr /C:"#deps 0," "%TEMP%\mf-deps.txt" >nul
set ZERO_RC=%errorlevel%
if "%ZERO_RC%"=="0" (
  echo [FAIL] header dependency tracking is DEAD -- objects recording "#deps 0":
  findstr /C:"#deps 0," "%TEMP%\mf-deps.txt"
  echo        effect: editing a header would NOT rebuild those objects ^(stale binary^)
  echo        repair: ninja -C build -t clean  ^&^&  tools\build-b1.cmd
  exit /b 9
)
echo [3/3] dependency self-check OK

echo [OK] build succeeded
exit /b 0
