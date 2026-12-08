@echo off
rem Makes the mod's sound files from your own copy of Dishonored: picks a few UI sounds out of the game's Wwise
rem banks and converts them to WAV in the "sounds" folder. Needs Python 3 and vgmstream-cli.exe in tools\vgmstream
rem (https://github.com/vgmstream/vgmstream/releases). install.cmd copies the sounds into the game folder.
setlocal
set "DISHONORED=C:\Program Files (x86)\Steam\steamapps\common\Dishonored"
if not "%~1"=="" set "DISHONORED=%~1"
if not exist "%DISHONORED%\DishonoredGame\CookedPCConsole\Bank_UI.pck" (echo Dishonored not found in "%DISHONORED%" & exit /b 1)
if not exist "%~dp0tools\vgmstream\vgmstream-cli.exe" (echo Put vgmstream-cli.exe in tools\vgmstream first & exit /b 1)
python -I "%~dp0research\sounds.py" "%DISHONORED%" "%~dp0sounds" "%~dp0tools\vgmstream\vgmstream-cli.exe" || exit /b 1
echo Sounds written to "%~dp0sounds"
