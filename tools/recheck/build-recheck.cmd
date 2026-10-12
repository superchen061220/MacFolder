@echo off
REM B1 复检 · 独立构建目录（不碰仓库里的 build\）
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set ROOT=C:\Users\19155\Desktop\MacFolder
set BDIR=%TEMP%\mf-recheck\build
if exist "%BDIR%" rmdir /s /q "%BDIR%"
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 ( echo [FAIL] vcvars64 & exit /b 4 )
echo === configure ===
"%CMAKE%" -S "%ROOT%" -B "%BDIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
if errorlevel 1 ( echo [FAIL] configure & exit /b 5 )
echo === build ===
"%CMAKE%" --build "%BDIR%"
if errorlevel 1 ( echo [FAIL] build & exit /b 6 )
echo [OK] build succeeded
exit /b 0
