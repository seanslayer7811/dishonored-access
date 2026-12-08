# Building Dishonored Access

You need Visual Studio 2022 Build Tools with the C++ workload (the scripts use its 32-bit `vcvars32.bat`).

- `build.cmd` builds the mod, `build\dinput8.dll`.
- `install.cmd "<game>\Binaries\Win32"` copies it into the game, with `nvda\nvdaControllerClient.dll` and any `sounds\*.wav`. Without an argument it uses the default Steam path.
- `extract-sounds.cmd "<Dishonored folder>"` makes the mod's sounds from your own copy of the game into `sounds\`. It needs Python 3 and `tools\vgmstream\vgmstream-cli.exe` with its DLLs, from the official Windows release at https://github.com/vgmstream/vgmstream/releases (`vgmstream-win.zip`).
- `installer\build-installer.cmd` builds `build\DishonoredAccessSetup.exe`, the one-file installer. It also needs `tools\vgmstream`.

The game's sounds and vgmstream are not in this zip. Game sounds must come from each player's own copy of the game.

## Where things are

- `src\dhaccess.cpp`: the proxy DLL, speech (NVDA, then the Windows voice) and the menu reader.
- `src\hud.inl`: in-game HUD text.
- `src\world.inl`: Unreal object reading, nearby things, categories, objectives, beacons, auto-walk, sound and keys.
- `src\nav.inl`: navigation mesh reading and pathfinding.
- `src\modmenu.inl`: the F6 mod menu and controller support.
- `installer\setup.cpp`: the installer.
- `research\`: tools used to work out the game (package extractor, AS2 disassembler, sound picker).

The game log is `dhaccess.log` next to the DLL in the game folder.
