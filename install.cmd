@echo off
rem Copies Dishonored Access into the game folder. uninstall.cmd removes it.
setlocal
set "GAME=C:\Program Files (x86)\Steam\steamapps\common\Dishonored\Binaries\Win32"
if not "%~1"=="" set "GAME=%~1"
if not exist "%GAME%\Dishonored.exe" (echo Dishonored.exe not found in "%GAME%" & exit /b 1)
copy /y "%~dp0build\dinput8.dll" "%GAME%\dinput8.dll" >nul || exit /b 1
copy /y "%~dp0nvda\nvdaControllerClient.dll" "%GAME%\nvdaControllerClient.dll" >nul || exit /b 1
if exist "%~dp0sounds\*.wav" (
    if not exist "%GAME%\sounds" mkdir "%GAME%\sounds"
    copy /y "%~dp0sounds\*.wav" "%GAME%\sounds\" >nul || exit /b 1
)
echo Installed Dishonored Access to "%GAME%"
