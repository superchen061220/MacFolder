@echo off
REM Measure DwmFlush pacing (diagnostic only; not part of the product build).
REM /Fo is REQUIRED here: without it cl writes d41-dwmflush.obj into the CALLER's cwd
REM   (measured 2026-10-17: two stray .obj files ended up in the repo root that way).
REM WARNING: THIS FILE MUST STAY ASCII-ONLY AND CRLF (see tools\build-b1.cmd warning 1):
REM   cmd parses batch text under the OEM code page (936) when launched without an
REM   inherited console, so non-ASCII comments get misparsed and cmd writes bogus
REM   "not recognized" lines to stderr on every run.
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
set SRC=%~dp0d41-dwmflush.cpp
set OUT=%TEMP%\d41-dwmflush.exe
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 ( echo [FAIL] vcvars64 & exit /b 4 )
cl /nologo /EHsc /std:c++17 /Fo"%TEMP%\d41-dwmflush.obj" /Fe:"%OUT%" "%SRC%" /link dwmapi.lib user32.lib >nul
set RC=%errorlevel%
if not "%RC%"=="0" ( echo [FAIL] compile rc=%RC% & exit /b 6 )
"%OUT%"
set RC=%errorlevel%
echo --- exit %RC% ---
exit /b %RC%
