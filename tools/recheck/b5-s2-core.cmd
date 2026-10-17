@echo off
REM B5 (2026-10-17): build + run the three B5 fixtures that link product sources directly.
REM   b5-test-config -- ConfigStore items[] round-trip (isolated workdir, no user config touched)
REM   b5-test-core   -- item model / undo stack / drop policy (pure logic)
REM   b5-recheck     -- INDEPENDENT recheck: real IDataObject -> real IDropTarget, real disk config
REM Each gets its OWN workdir so one fixture can never see another's leftovers.
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set SRC=C:\Users\19155\Desktop\MacFolder\tools\recheck
set BDIR=%TEMP%\mf-recheck\build-tests
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 ( echo [FAIL] vcvars64 & exit /b 4 )
if not exist "%TEMP%\mf-recheck" mkdir "%TEMP%\mf-recheck"
if not exist "%BDIR%" mkdir "%BDIR%"
"%CMAKE%" -S "%SRC%" -B "%BDIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release > "%TEMP%\mf-recheck\tests-configure.log" 2>&1
if errorlevel 1 ( echo [FAIL] configure & type "%TEMP%\mf-recheck\tests-configure.log" & exit /b 5 )
"%CMAKE%" --build "%BDIR%" --target b5-test-config b5-test-core b5-recheck > "%TEMP%\mf-recheck\tests-build.log" 2>&1
if errorlevel 1 ( echo [FAIL] build & type "%TEMP%\mf-recheck\tests-build.log" & exit /b 6 )

set RUN=%TEMP%\mf-recheck\b5-all-run
if exist "%RUN%" rmdir /s /q "%RUN%"
mkdir "%RUN%\cfg"
mkdir "%RUN%\core"
mkdir "%RUN%\recheck"

set RC=0
echo ===== b5-test-config =====
"%BDIR%\bin\b5-test-config.exe" "%RUN%\cfg"
if not "%errorlevel%"=="0" set RC=1
echo ===== b5-test-core =====
"%BDIR%\bin\b5-test-core.exe" "%RUN%\core"
if not "%errorlevel%"=="0" set RC=1
echo ===== b5-recheck =====
"%BDIR%\bin\b5-recheck.exe" "%RUN%\recheck"
if not "%errorlevel%"=="0" set RC=1
echo --- overall exit %RC% ---
exit /b %RC%
