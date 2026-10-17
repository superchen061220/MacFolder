@echo off
REM Compile ONLY src\ui\FolderWindowB5.cpp with full diagnostics, no other noise.
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d C:\Users\19155\Desktop\MacFolder
cl /nologo /c /TP /EHsc /std:c++20 /utf-8 /W4 /DNOMINMAX /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /I src /FoC:\Users\19155\AppData\Local\Temp\b5obj\ src\ui\FolderWindowB5.cpp
echo --- rc=%errorlevel% ---
