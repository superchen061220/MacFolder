@echo off
REM B5 (2026-10-17): build ONLY the B5 fixtures (b5-test-config) and run it.
REM Kept separate from build-tests.cmd because that one builds every diagnostic
REM target in the folder; for the S1 checkpoint we only need the config round-trip.
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set SRC=C:\Users\19155\Desktop\MacFolder\tools\recheck
set BDIR=%TEMP%\mf-recheck\build-tests
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 ( echo [FAIL] vcvars64 & exit /b 4 )
if not exist "%BDIR%" mkdir "%BDIR%"
"%CMAKE%" -S "%SRC%" -B "%BDIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release > "%TEMP%\mf-recheck\tests-configure.log" 2>&1
if errorlevel 1 ( echo [FAIL] configure & type "%TEMP%\mf-recheck\tests-configure.log" & exit /b 5 )
"%CMAKE%" --build "%BDIR%" --target b5-test-config > "%TEMP%\mf-recheck\tests-build.log" 2>&1
if errorlevel 1 ( echo [FAIL] build & type "%TEMP%\mf-recheck\tests-build.log" & exit /b 6 )
REM The run dir is wiped every time so a stale folders.json can never make the run green.
set RUN=%TEMP%\mf-recheck\b5-config-run
if exist "%RUN%" rmdir /s /q "%RUN%"
mkdir "%RUN%"
"%BDIR%\bin\b5-test-config.exe" "%RUN%"
set RC=%errorlevel%
echo --- exit %RC% ---
exit /b %RC%
