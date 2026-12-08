@echo off
rem Builds build\DishonoredAccessSetup.exe: the mod, the NVDA client and vgmstream in one installer.
setlocal
cd /d "%~dp0.."
call "%~dp0..\build.cmd" || exit /b 1
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul 2>nul || exit /b 1
cd installer
copy /b /y "..\tools\vgmstream\COPYING" + "..\nvda\license.txt" licenses.txt >nul
rc /nologo /fo ..\build\setup.res setup.rc >..\build\setup.log 2>&1 || (type ..\build\setup.log & exit /b 1)
cl /nologo /std:c++17 /EHsc /O2 /MT /W3 /DUNICODE /D_UNICODE setup.cpp ..\build\setup.res /Fo..\build\setup.obj /Fe..\build\DishonoredAccessSetup.exe /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib ole32.lib advapi32.lib >>..\build\setup.log 2>&1 || (type ..\build\setup.log & exit /b 1)
echo Built build\DishonoredAccessSetup.exe
