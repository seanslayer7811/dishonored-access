# Dishonored Access

A screen reader mod for Dishonored (Steam). It reads the game's menus aloud through NVDA, or through the Windows voice when NVDA isn't running.

## Install

The easy way: run `DishonoredAccessSetup.exe`. It finds Dishonored in your Steam libraries (or asks for the folder), installs the mod, and makes the mod's sounds from your own copy of the game. Run it again to update or remove the mod. Every question is a standard Windows message box. `installer\build-installer.cmd` builds it into `build\` (it bundles the mod, the NVDA client and vgmstream; their licenses are inside as `licenses.txt`).

By hand:

1. Run `build.cmd`. It needs Visual Studio 2022 Build Tools and builds 32-bit `build\dinput8.dll`.
2. Run `install.cmd`. It copies `dinput8.dll` and `nvdaControllerClient.dll` into `Dishonored\Binaries\Win32`.
3. Start the game. You'll hear "Dishonored Access loaded".

`uninstall.cmd` removes both files.

## What is read

- The title screen ("Press any key").
- Every menu list: main menu, new game, missions, load and save, options, the pause menu, and journal or shop lists. Moving the selection says the item.
- Option values: on/off, steppers, sliders and key bindings are read with the line ("Music Volume, 90"). Changing a value says only the new value.
- Tabs and sub-tabs ("AUDIO tab").
- Dialog messages before their buttons ("Do you want to quit the game? YES").
- Descriptions shown beside a selection, such as difficulty descriptions.
- Locked entries ("DISHONORED, 01, locked") and empty lists ("Empty").
- The brightness screen: its title, instructions and value.

## Keys

The PC menus only switch tabs with the mouse. The mod adds these keys:

| Key | Action |
| --- | --- |
| `[` | Previous tab |
| `]` | Next tab |
| `-` | Previous sub-tab |
| `=` | Next sub-tab |

The game's own keys still work: arrow keys move, Enter accepts and Escape goes back.

## In the game

The HUD is read as it changes:

- The object under the crosshair, with what you can do with it ("Door, Open").
- Short messages under the crosshair and game messages.
- Tutorial hints and tutorial windows.
- Objective popups ("OBJECTIVE UPDATED, ...") and target notifications.
- Pickups as they are logged.

Pickups are also said once when you come within 3 meters ("Elixir nearby, 2 meters, 11 o'clock").

Directions are clock positions from where you face: 12 o'clock is straight ahead, 3 o'clock is to your right. Heights over 2.5 meters are said as "up" or "down".

| Key | Action |
| --- | --- |
| `Shift+Page Up` / `Shift+Page Down` | Previous / next category: Quest, Items, Objects, Enemies, People. Says how many and the closest |
| `Page Up` / `Page Down` | Previous / next thing in the category, closest first. It becomes the target |
| `Home` | Say the target again, with distance and direction |
| `Shift+Home` | Auto-walk to the target. Press again, or A, S or D, to stop |
| `Ctrl+Home` | Stealth takedown: sneak up behind the picked person (or the closest enemy) and assassinate them. Press again, or A, S or D, to stop |
| `Alt+Home` | Navigation sound on or off, for walking there yourself |
| `;` | Things within 15 meters, closest first |
| `,` | People within 30 meters (guards, civilians, wolfhounds...) |
| `'` | The current target: name, distance and direction |
| `\` | Next quest target, when several tasks are marked (goes back to the Quest category) |
| `/` | Navigation sound on or off (same as Alt+Home) |

With nothing picked, the target is the quest target. A target that is picked up or destroyed falls back to the quest target.

### Beacons

The route to the target follows the level's walkable navigation mesh, around walls and objects (`src/nav.inl`). Beacons sit at every turn of the route and every 10 meters along it. The navigation sound is off until you turn it on with Alt+Home (or `/`). Then the mod plays a short ping from the direction of the next beacon. The ping is panned left and right, higher when the beacon is above you, lower when it is below, muffled when it is behind you, and quicker as you get close. Reaching a beacon chimes (a short tick at a turn) and says the distance left. The last beacon is the target itself ("Arrived").

If you stray 4 meters off the route, or the target moves 3 meters, the route is planned again. If no walkable path is found (no navmesh yet, or the target is off it), the route is a straight line, and the log says why. Beacons are silent while the game is paused or loading. Auto-walk and takedowns use the same route without the ping, with only the chimes and the distance left. A blink, a fall, or possessing a rat, fish or person plans the route again from the new place.

### Mod menu

`F6` opens and closes the mod menu. `Up` and `Down` pick a setting, `Left` and `Right` change it (hold to repeat).

With a controller: click both sticks together (L3 + R3) to open or close it, use the D-pad the same way as the arrow keys, and B closes it. While the menu is open the game gets no controller input (the mod points the game's `XInputGetState` import at its own filter), and clicking both sticks together is never passed to the game. Settings are saved to `dhaccess.ini` next to the DLL.

- Beacon volume (0 to 100, plays a ping at the new volume)
- Sound effects volume (chimes, turns, menu sounds)
- NVDA volume (10 to 100 percent) and NVDA speed (50 to 200 percent), as a share of NVDA's own settings, for the mod's speech only. They need NVDA 2024.1 or later (the mod sends SSML with `<prosody>`); with an older NVDA the log says so and they are ignored.
- Windows voice volume and speed, used when NVDA is not running
- Nearby pickup announcements on or off

Beacons and auto-walk pause while the menu is open.

### Sounds

The mod's sounds are the game's own UI sounds: the beacon ping is the menu move sound, a 10-meter beacon is the journal marker sound, a turn is the menu change sound, and arriving is the objective-task-completed sound. Run `extract-sounds.cmd "<Dishonored folder>"` once to make them from your copy of the game (it needs Python and `tools\vgmstream\vgmstream-cli.exe`), then `install.cmd`. Without the files the mod uses built-in tones.

### Auto-walk

Shift+Home turns your view toward the next beacon and holds the forward key (W) until you arrive. On arrival it turns your view onto the target itself, up or down as well, so the crosshair is on it and the HUD says what it is and what you can do ("Door, Open"). Pressing Shift+Home while already at the target just aims at it. Moving (W, A, S or D) cancels the aim. If you stop moving for 2 seconds it jumps once, then plans again, then gives up with "Stuck". It uses the default W key for forward.

The view is steered every frame toward a point a little way along the route, easing into turns, so the walk is a smooth curve with no stopping at beacons. A tutorial or note window that opens on the way pauses the walk until you close it.

On the way it deals with what is in the path. A door ahead whose crosshair text offers Open is opened with F, and the walk waits a moment for it to swing. A door standing open with its leaf in the way is closed and opened again, so it swings away from you (doors open away from whoever opens them). A locked door shows "<Name> Key needed" by the crosshair: the walk goes to that key (the nearest key if the door names none), picks it up, or sneaks up behind the person carrying it and pickpockets it, says "Got the <key>. Back to the door", and carries on. Walls come from the navigation mesh itself: every mesh edge that joins no other walkable area is a wall, a ledge or a drop. Each frame the heading is pushed away from walls within 70 cm, harder the closer, so the walk keeps off them and down the middle of doorways, and routes keep 60 cm off corners and door frames. The pawn's own speed shows a snag at once: holding W for over half a second while moving under 0.5 m/s is "blocked". Next to a door, that turns to the door and opens it, or closes and reopens it. Otherwise it slides sideways for 0.4 s, toward the side with fewer walls and the way the route turns, and toward the other side the next time. Mod key presses are held for 0.1 s, because the game reads keys once a frame and misses an instant press. Where floors don't join on the navigation mesh, it adds climb links (a ledge up to 2.5 m, where the edges come within 1.3 m) and drop links (0.4 to 6 m down), which a route uses only when walking can't get there. The walk holds Space at a climb and walks off at a drop; one that doesn't work is marked and planned around. A door locked with no key anywhere ("Cannot be opened at this time") is treated as a wall, and another way is looked for. When no way reaches the target at all, the walk goes to the closest reachable spot and says "No way found further". Then it explores for up to a minute: crawling crouched, then climbing, toward the target, 45 and 90 degrees either side, and behind. Each climb or crossing starts the directions over. While it is off the mesh (up on crates or the top of a cell) it heads straight for the target and plans normally again once it is back on walkable floor. It crouches when the game hints "Press [C]" at a crawlspace, and as one of the stuck steps. Every walk starts by releasing the keys the mod uses, so a key left held from a closed game can't stop it. When stuck it steps back and to one side, then the other, then jumps (holding Space, which also climbs a ledge), then plans again. A route that ends below a target 1 to 3.3 meters up climbs to it; one that ends above a drop of up to 4.5 meters steps off. If you take damage on the way, the walk stops ("Taking damage"), since walking on would take you through whoever is attacking.

Many objective markers are not on the walkable floor: up on a ledge, under water, in the air over a bridge. The route then ends on the walkable floor nearest the marker (within about 25 meters, height counting one and a half times), and arrival says what is left: "Arrived. Find the supply chest in the sewers. Target is 4 meters up" means climb or blink, "down" means drop or dive, and "beyond the walkable floor" means a gap to cross. The view still turns to the marker itself. `research/levelaudit` has every mission's objectives and their markers read from the level files (`tables.md`), the ones auto-walk cannot stand on (`problems.txt`), and the scripts that made them. Checked against the Dishonored Wiki walkthroughs, the markers are where the walkthrough sends you; the ones off the floor are the climbs, swims and blinks it describes (the footbridge in Coldridge, the dive from the bridge, the waterlock into Dunwall Tower).

### Stealth takedown

Ctrl+Home takes down the person you picked with Page Up / Page Down, or else the closest enemy within 50 meters. It switches on sneak mode (C) and plans a route that keeps out of every enemy's view (ground in front of an enemy costs more, the nearer and the more squarely in front, the more), to the spot just behind the person. As they patrol, the route follows them. Once you are within 1.5 meters behind them, it attacks (left mouse), which is the game's silent assassination on an unaware enemy, and says "Takedown done". If a guard spots you (their AI's `Enemy` becomes you), it stops with "Spotted". It does not work while possessing. Holding Ctrl is the game's block and its non-lethal choke key, so the press itself is harmless.
Objective targets come from the game's objective list (`DishonoredObjectivesComponent`): every active task's target actors.

## How the world is read

`src/world.inl` reads the game's Unreal objects through its global object and name tables (GObjects 01423630, GNames 01435674). Every field is looked up by name through the class reflection data, so only those two addresses and the core object layout are tied to the exe build. Names of things come from each actor's tweaks object (`DisTweaks_InteractableInterface.m_Name`), the same text the HUD shows. `src/hud.inl` reads the HUD movie (UI_HUD_SF).

## How it works

The mod is a `dinput8.dll` proxy. Every Dishonored menu is a Scaleform GFx 3 (ActionScript 2) movie. The mod finds the open movies through the game's GFx engine (`GGFxEngine`, 01458F54), then replaces the movie view's `Advance` slot (vtable +94). That way it runs on the game thread after each movie frame.

Each menu registers its arrow keys with `_root.inputs` (the game's `InputsManager`). The mod reads `_root.inputs.InputsArray[down/right].targetMc` to find the active list (a `_common.SelectionHandler`), reads its `_curSelection`, and reads the selected element's text fields with `GetVariable` (view vtable +44). The tab keys call `_root.inputs.InputDelegate("RB", ...)`, the same call a gamepad button makes.

The `research` folder has the tools used to work this out: an LZO package extractor, an AS2 disassembler, and the native-function finder.

Only the Steam `Dishonored.exe` with timestamp 620EAE07 is supported. On any other build the mod says "this game version is not supported".

## Not tested yet

The in-game menus (pause menu, journal, shop, mission stats, power wheel) use the same list and tab classes, so they should read the same way. They haven't been tried in play, because starting a new game would have overwritten the existing autosaves. The pause menu movie (UI_PauseMenu_SF) was checked: it uses the same SelectionHandler and InputsManager classes.

Auto-walk, aim on arrival and the takedown were tested in Coldridge Prison. Blink and possession are handled (the route is planned again after any jump or change of body) but have not been tried in play, because the save in use is before those powers.

The log is `dhaccess.log`, next to the DLL.
