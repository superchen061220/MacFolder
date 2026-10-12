@echo off
REM 构建复检夹具（独立目录；含 test-hdr / test-config）
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set SRC=%TEMP%\mf-recheck\src
set BDIR=%TEMP%\mf-recheck\build-tests
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 ( echo [FAIL] vcvars64 & exit /b 4 )
"%CMAKE%" -S "%SRC%" -B "%BDIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release > "%TEMP%\mf-recheck\tests-configure.log" 2>&1
if errorlevel 1 ( echo [FAIL] configure & type "%TEMP%\mf-recheck\tests-configure.log" & exit /b 5 )
"%CMAKE%" --build "%BDIR%" > "%TEMP%\mf-recheck\tests-build.log" 2>&1
if errorlevel 1 ( echo [FAIL] build & type "%TEMP%\mf-recheck\tests-build.log" & exit /b 6 )
echo [OK] tests built
exit /b 0
