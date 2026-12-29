<img src="logo.png" alt="mw3-wrapper logo" width="128">

# MechWarrior 3 wrapper for Windows 11

Makes the original MechWarrior 3 (1999) and its expansion, Pirate's Moon, playable on Windows 11. It is a single
file, `ddraw.dll`, that sits next to the game, recognises which of the two it is, and:

- draws the graphics with OpenGL, at your monitor's resolution
- fixes the game clock, which breaks the physics on modern PCs
- limits the frame rate to 60 fps
- keeps mechs from sliding too fast on steep slopes because of the higher frame rate
- keeps distant mechs from being flung away on steep slopes, a bug in the original games (tentative: not confirmed in play yet)
- keeps volleys and turrets at their original pace despite the higher frame rate (confirmed in MechWarrior 3; not yet
  checked in Pirate's Moon)
- keeps the sensors and steering of computer pilots (enemies and lancemates) at their original pace too (tentative: not
  confirmed in play yet)
- maps the mouse correctly to the game's screen
- shows missions in widescreen, with the instruments at the real screen edges (menus are 4:3 pictures and stay 4:3)
- runs borderless, fullscreen or in a window, and makes Alt+Tab work
- plays the CD music from files, so you do not need the disc in the drive
- opens a launcher with display options, which also finds and adds missing music and videos, and shows whether the game
  is patched and has its CD

No game files, music or videos are included. You need your own copy of each game.

This is an unofficial fan project. It is not affiliated with or endorsed by the owners of MechWarrior.

> **Game versions used:** the wrapper was developed and tested on
>
> - MechWarrior 3 with the official **1.2 patch** and the **Fix and No-CD patch for 1.2**
> - Pirate's Moon **1.0**, as installed from the disc and with a No-CD patch
>
> The patches are not included here. Other versions, and MechWarrior 3 1.2 without the No-CD patch, have not been
> tested.

## Setup

**You need**

- Windows 11
- One or both games:
  - MechWarrior 3, updated to version 1.2 (the main menu shows `1.2.22.0` in the corner)
  - Pirate's Moon 1.0. It runs on its own, and must be in a different folder from MechWarrior 3
- A graphics driver with OpenGL 3.3 or newer

**Steps**

1. Download `ddraw.dll` and `mw3wrap.ini` from this repository's **Releases** page.
2. Open the folder that contains `Mech3.exe`, for example `C:\MicroProse\MechWarrior3`.
   For Pirate's Moon this is usually `C:\MicroProse\MechWarrior 3 Pirate's Moon`.
3. If there is already a `ddraw.dll` in that folder, move it somewhere safe. It belongs to another wrapper.
4. Copy both downloaded files into the folder. Do **not** put them in `C:\Windows`.
5. Insert the game's disc or mount your disc image. With a No-CD patch the games start without it.
6. Start `Mech3.exe`. The [launcher](#launcher) opens. Choose your options, add the music and videos if they are
   missing, and press **Play**.

If you have both games, do this for each folder. The files are the same.

To check that it is working, open `mw3wrap.log`, which appears in the same folder. The first line should say
`MW3 wrapper loaded`.

**To uninstall,** delete `ddraw.dll`, `mw3wrap.ini` and `mw3wrap.log` from the game folder.

## Launcher

The launcher opens when you start the game. It is part of `ddraw.dll`, so there is no extra program to install.

- **Display:** borderless fullscreen, fullscreen or a window, the window's size, the shape of the mission picture and
  the 3D detail. By default everything matches your screen.
- **Game:** shows whether MechWarrior 3 has the 1.2 patch, and whether the game's CD is in a drive. A mounted disc image
  counts as a CD, and the line updates when you insert or mount one. If your copy starts without the CD, it says so.
  These lines only inform you: you can always press **Play**.
- **Music and Videos:** shows whether the game has its music and, for MechWarrior 3, its videos. If something is
  missing, the launcher looks for it in the game folder, and for videos also in your CD drives. You can also choose a
  file or folder yourself. **Add** copies the files into the game folder.

To start the game directly, untick **Show this window every time**. Hold Shift while starting the game to see the
launcher again.

### Music

Both games play their music from audio tracks on the CD: track 2 in the menus and track 3 in missions. The wrapper
can play them from files in a folder named `music` next to `Mech3.exe`. The launcher can add them from:

- a disc image made of a `.cue` and its `.bin` files
- a folder with audio files that have the track number in their name, such as `Track02.wav`. WAV, FLAC, MP3, M4A and
  WMA files should work; only WAV has been tested

An `.iso` file cannot contain CD music, because that format only holds the data part of a disc. Without music files,
the game uses the CD drive as before.

`extract-music.ps1` copies the music out of a `.cue` image without the launcher:

```powershell
powershell -ExecutionPolicy Bypass -File extract-music.ps1 "D:\Images\MW3.cue" "C:\MicroProse\MechWarrior3\music"
```

### Intro and briefing videos (MechWarrior 3)

The installer may leave the videos on the CD, and with the No-CD patch the game then skips them. The launcher can add
them from the disc, its `VIDEO` folder, or a disc image (`.iso`, or `.cue` with its `.bin` files). They end up in a
folder named `video` next to `Mech3.exe`. Pirate's Moon has no videos.

## Settings

The launcher changes the most useful settings. For the rest, edit `mw3wrap.ini` in Notepad and restart the game.

| Setting | Default | What it does |
| --- | --- | --- |
| `Launcher` | `1` | `1` = show the launcher, `0` = only when Shift is held while the game starts |
| `MaxFPS` | `60` | Frame rate limit. Higher values are untested and may upset the physics. `0` = no limit |
| `FixClock` | `1` | Uses the corrected game clock. Leave this on |
| `GentleSlopes` | `0` | MechWarrior 3: `1` = mechs slide even less on steep ground, with the lower strengths of Pirate's Moon |
| `VSync` | `0` | `1` = sync to the monitor |
| `RenderScale` | `0` | 3D detail. `0` = automatic: missions are drawn at up to twice the size they are shown at and shrunk, which calms shimmering textures. `1` = original, up to `8` |
| `DisplayMode` | `borderless` | `borderless`, `fullscreen` or `windowed`, see below |
| `WindowSize` | `auto` | Size of the picture in windowed mode, such as `1280x720`. `auto` = two thirds of the screen |
| `Widescreen` | `1` | `1` = missions fill a wide monitor and show more at the sides, `0` = always 4:3 |
| `MissionShape` | `auto` | Shape of missions, such as `16:9`. `auto` = match the screen or window |
| `Stretch` | `0` | `1` = stretch the 4:3 menus to fill the screen |
| `Mipmaps` | `1` | Smoother distant textures |
| `Anisotropy` | `8` | Sharper textures at an angle. `1` = off |
| `ConfineMouse` | `1` | Keeps the mouse inside the game. In a window, only during missions |
| `Music` | `1` | Plays the CD music from the `music` folder, if there is one. `0` = only from a real disc |
| `Log` | `1` | Writes `mw3wrap.log` |
| `DebugShotSeconds` | `0` | Saves a picture every N seconds, for bug reports. `0` = off |

### Display modes

Press **Alt+Enter** at any time to switch to a window and back.

- **`borderless`** fills the screen. It minimises when you switch to another program, or stays in view if you
  have more than one monitor.
- **`fullscreen`** is similar, but always minimises and lets the graphics driver take over the display. With
  Windows HDR on, the colours can differ from the other modes and the screen can flash black when you switch.
- **`windowed`** is a normal window you can resize. Its position is saved in `mw3wrap.ini` as `WindowRect`.
  After switching to another program, click in the picture to give the mouse back to the game; that click does
  nothing else. During a mission, press Alt+Tab to get the mouse out of the picture.

## Troubleshooting

- **No `mw3wrap.log` appears:** `ddraw.dll` is not in the same folder as `Mech3.exe`, `Log` is set to `0`, or
  Windows does not let the game write to that folder.
- **Message about OpenGL 3.3:** update your graphics driver.
- **Antivirus warning:** the DLL is not signed, so some programs may flag it. You can build it yourself from
  the source instead.
- **No music:** see [Music](#music). `mw3wrap.log` says how many music files were found.
- **The intro is skipped:** see [Intro and briefing videos](#intro-and-briefing-videos-mechwarrior-3).
- **Colours look pale with Windows HDR on:** the game has no HDR, so Windows converts its colours. Turn HDR off
  with Win+Alt+B, or adjust the SDR brightness in the Windows HDR settings.
- **Missions are still 4:3:** widescreen needs one of the game versions listed above and a wide monitor or window.
  `mw3wrap.log` says which game was recognised and whether widescreen is on.
- **Pirate's Moon asks for DirectX 7:** you do not need to install it. Check that the newest `ddraw.dll` from this
  repository is in the Pirate's Moon folder.
- **Instant Action gets stuck:** see [Known issues](#known-issues).
- **Anything else:** open an issue, say what you were doing, and attach `mw3wrap.log`. Copy the log before you
  start the game again, because it is overwritten each time.

## Known issues

Not confirmed as fixed. Entries marked "Potential" were found in the code and have not been seen in play.

### Rare: Instant Action getting stuck after pressing Accept

- **What happened:** after choosing a mech and pressing **Accept**, the mission never loaded and the game stayed on that
  screen.
- **How often:** rarely, about twice during development, in MechWarrior 3. The same steps worked on another try.
- **Status:** unclear. A later change may have fixed it, or it may not be a problem with the wrapper at all.
- **Cause:** not known. The game loads missions in a second thread while the main one waits for it, so that thread may
  be stopping or never finishing.
- **If it happens:** close the game with Task Manager and start it again.
- **Helpful in a report:** `mw3wrap.log`, copied before you start the game again, the map and mech you chose, and
  whether it was the first mission since starting the game.

### Potential: ground or structures collapsing too fast (Pirate's Moon)

Found in the game's code, not seen in play.

- **What could happen:** something that gives way under a mech's weight may do so about twice as fast at 60 fps as at 30.
- **Not known:** whether any map uses this, and what exactly gives way.
- **If you see it:** note the mission and the place, and try `MaxFPS=30` in `mw3wrap.ini` to compare.

## Fixed issues

Behaviour that changed with the frame rate, and one bug of the original games. If one of these still looks wrong, please
report it with the mission and `mw3wrap.log`.

| Issue | MechWarrior 3 | Pirate's Moon |
| --- | --- | --- |
| Missiles arriving in a stream without a pause, for example from the two launching platforms in Operation 1, Mission 2 | Fixed, confirmed in play | Fixed, not yet checked in play |
| Mechs sliding too fast on steep slopes | Fixed, confirmed in play | Fixed, confirmed in play |
| Distant mechs being flung away on steep slopes (original bug) | Tentative | Tentative |
| Enemies and lancemates updating their sensors too often, and walking straight on for too short a time when about to overrun a target | Tentative | Tentative |

"Tentative" means the fix is in, but its effect has not been confirmed in play.

## What has been tested

| Works | Not tested yet |
| --- | --- |
| Both games: menus, Instant Action, mouse, keyboard, widescreen at 3440x1440, borderless, windowed, Alt+Tab, Windows HDR on and off, music from WAV files, the launcher. MechWarrior 3: the intro video, changing the resolution in the game's options, the first campaign missions (played into Operation 1, Mission 3) | `DisplayMode=fullscreen`, more than one monitor, other widescreen shapes, campaign and briefing videos, music formats other than WAV, the rest of MechWarrior 3's campaign, Pirate's Moon's campaign, multiplayer, joysticks, the games' software renderer (the wrapper is made for the 3D card mode and only accepts 16-bit color) |

## Building from source

1. Install Visual Studio 2022 with **Desktop development with C++**.
2. Run `build.bat`.
3. Copy `build\ddraw.dll` and `mw3wrap.ini` next to `Mech3.exe`.

## How it works

- **Graphics:** the game uses DirectDraw 4 and Direct3D 3 (DirectX 6), which are translated to OpenGL. When the
  game draws directly on the picture, only the pixels it changed are copied over the 3D scene.
- **Clock:** the game keeps `GetTickCount()*0.001` in a 32-bit float, so its time step gets coarser the longer
  Windows has been running (0.125 s after about 12 days). The wrapper counts from the start of the game
  instead, with a precise timer.
- **Slopes:** the games push mechs down steep slopes partly by a fixed amount per frame, so more frames meant a harder
  push. The wrapper sets that amount from the frame time, as strong as it was at 30 fps: the games' own ground code has
  1/30 second built in.
- **Far mechs on slopes (tentative, not confirmed in play yet):** for mechs more than 800 units away, the games triple the whole sliding speed in every frame on
  steep ground, so it could grow without limit. The wrapper triples only the part that the frame added.
- **Volleys and turrets (confirmed in MechWarrior 3; not yet checked in Pirate's Moon):** the games launch the shots of a volley one per frame, and
  in MechWarrior 3 each turret can fire only in its own turn, one turret per frame. The wrapper does both 30 times per second.
  Reload times are not touched.
- **Computer pilots (tentative, not confirmed in play yet):** mechs take turns updating their sensors, one per frame, and a
  pilot who is about to overrun his target walks straight on for 8 frames. Both now count 30 frames per second. What the
  pilots decide is not touched.
- **Launcher:** the wrapper takes over the program's first instruction in memory, shows the launcher, and then lets the
  game start normally.
- **Patch and CD lines in the launcher:** the version is read from the details of `Mech3.exe`. For the CD, the launcher looks
  for the same file as the game does: `video\c1.avi` for MechWarrior 3, `data.tag` for Pirate's Moon. The wrapper does
  not change the games' own CD checks.
- **Input:** DirectInput still works on Windows 11. The wrapper reconnects devices after the game loses focus.
- **Mouse in a window:** window mode is an addition of the wrapper, so this is about the wrapper and changes nothing in how the
  games play. The games were made to fill the screen: they hide the Windows pointer for good, and their message boxes never
  read window messages. The wrapper therefore shows and hides the pointer itself, and handles moving and resizing the
  window while such a box is open.
- **Alt+Tab:** Windows applies a compatibility fix to `Mech3.exe` that swallows Alt+Tab and the Windows key. The
  wrapper refuses that one keyboard hook.
- **DirectX 7 check:** Pirate's Moon only starts if DirectX 7 is present, but draws with the same older interfaces
  as MechWarrior 3. The wrapper answers the check.
- **Widescreen:** the mission video modes, field of view and instrument positions are changed in memory, after
  checking that the program is the expected version. `Mech3.exe` itself is never modified.
- **Two games, one DLL:** both games share most of their code, but it sits at different addresses. `src/game.cpp`
  has one table of addresses per game.
- **Escape menu:** the game blurs the picture behind it in a buffer that is too small for widescreen, which would
  crash MechWarrior 3. The wrapper makes the buffer larger.
- **Music:** the games control the CD drive through Windows' MCI commands. If there are music files, the wrapper answers
  those commands itself and plays the files with Windows Media Foundation.
- **Video volume:** videos follow the sound volume setting, whose default makes them much quieter than the music. The
  wrapper plays them at full loudness at that default.

| File | Purpose |
| --- | --- |
| `src/common.h` | Shared declarations and settings |
| `src/ddraw.cpp` | DirectDraw and Direct3D objects the game talks to |
| `src/gl.cpp` | OpenGL renderer |
| `src/hooks.cpp` | Startup, settings, clock, frame cap, window, mouse, input, fonts |
| `src/game.cpp` | Recognises the game, and whether it asks for its CD; widescreen missions: video modes, field of view, instrument positions; slopes; pace of volleys, turrets and computer pilots; video volume |
| `src/music.cpp` | Plays the CD music from files |
| `src/launcher.cpp`, `src/launcher.h` | The launcher window |
| `src/launcher.ico`, `src/launcher.rc` | The launcher's icon, built into the DLL |
| `src/import.cpp` | Finds the game's CD, and finds music and videos and copies them from folders and disc images |
| `src/ddraw.def` | Names the DLL exports |
| `test/smoke.cpp` | Pixel test for the DLL (written, but not run successfully yet) |
| `logo.png` | The logo. Original work, made without any game files |
| `build.bat` | Builds `build/ddraw.dll` |
| `mw3wrap.ini` | Default settings |
| `extract-music.ps1` | Copies the music tracks out of your own disc image |
| `.gitignore` | Keeps compiled output, game files, music and videos out of the repository |
| `LICENSE` | MIT license |

## License

MIT, see `LICENSE`. It covers the wrapper only. MechWarrior 3 belongs to its respective owners.

Written with [Claude Code](https://claude.com/claude-code).
