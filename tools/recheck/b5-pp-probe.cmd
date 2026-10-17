@echo off
REM Probe: where does FolderWindow.h's class declaration land after preprocessing?
REM Question being answered: FolderWindowB5.cpp reports "FolderWindow is not a class",
REM so either the header was cut short, or something inside it closes namespace mf early.
setlocal
set VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d C:\Users\19155\Desktop\MacFolder
cl /nologo /P /TP /EHsc /std:c++20 /utf-8 /DNOMINMAX /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /I src src\ui\FolderWindowB5.cpp /FoC:\Users\19155\AppData\Local\Temp\b5pp.txt >nul 2>&1
if errorlevel 1 echo [preprocess rc=%errorlevel%]
echo --- tail of preprocessed output ---
powershell -NoProfile -Command "$t=[IO.File]::ReadAllText('C:\Users\19155\AppData\Local\Temp\b5pp.txt'); $lines=$t -split \"`n\"; Write-Output ('lines=' + $lines.Count); $lines | Select-Object -Last 40"
