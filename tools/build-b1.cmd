@echo off
REM MacFolder B1 构建脚本 —— 在 MSVC 环境下配置 + 构建
REM 用法：tools\build-b1.cmd [Release|Debug]
REM 为什么用 .cmd：需要先 call vcvars64.bat 再跑 cmake/ninja，PowerShell 的管道捕获在 ACP=936 下
REM 会把原生程序 stdout 按 GBK 解码成乱码（本机实测教训）。故用 cmd + 重定向落盘。
REM ⚠ .cmd 必须是 CRLF（裸 LF 有风险）—— 本文件由 write 工具生成（LF），下面统一转换。
setlocal
set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release

set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
set VCVARS=%VSROOT%\VC\Auxiliary\Build\vcvars64.bat

if not exist "%CMAKE%" (
  echo [FAIL] cmake not found: %CMAKE%
  exit /b 3
)
if not exist "%VCVARS%" (
  echo [FAIL] vcvars64.bat not found: %VCVARS%
  exit /b 3
)

call "%VCVARS%" >nul 2>&1
if errorlevel 1 (
  echo [FAIL] vcvars64.bat failed
  exit /b 4
)

echo [1/2] configure
"%CMAKE%" -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
if errorlevel 1 (
  echo [FAIL] configure failed
  exit /b 5
)

echo [2/2] build
"%CMAKE%" --build build --config %CONFIG%
if errorlevel 1 (
  echo [FAIL] build failed
  exit /b 6
)

echo [OK] build succeeded
exit /b 0
