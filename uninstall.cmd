@echo off
setlocal
set "GAME=C:\Program Files (x86)\Steam\steamapps\common\Dishonored\Binaries\Win32"
if not "%~1"=="" set "GAME=%~1"
del /q "%GAME%\dinput8.dll" "%GAME%\nvdaControllerClient.dll" 2>nul
if exist "%GAME%\sounds" rmdir /s /q "%GAME%\sounds"
echo Removed Dishonored Access from "%GAME%"
