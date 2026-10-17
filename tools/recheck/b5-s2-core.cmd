@echo off
REM B5 (2026-10-17): build + run BOTH pure-logic fixtures (config round-trip + item/undo/drop core).
REM No product build needed -- these link the product sources directly.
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
"%CMAKE%" --build "%BDIR%" --target b5-test-config b5-test-core > "%TEMP%\mf-recheck\tests-build.log" 2>&1
if errorlevel 1 ( echo [FAIL] build & type "%TEMP%\mf-recheck\tests-build.log" & exit /b 6 )

set RUN=%TEMP%\mf-recheck\b5-core-run
if exist "%RUN%" rmdir /s /q "%RUN%"
mkdir "%RUN%"

set RC=0
echo ===== b5-test-config =====
"%BDIR%\bin\b5-test-config.exe" "%RUN%"
if not "%errorlevel%"=="0" set RC=1
echo ===== b5-test-core =====
"%BDIR%\bin\b5-test-core.exe" "%RUN%"
if not "%errorlevel%"=="0" set RC=1
echo --- overall exit %RC% ---
exit /b %RC%
