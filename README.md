# MechWarrior 3 wrapper for Windows 11

Makes the original MechWarrior 3 (1999) and its expansion, Pirate's Moon, playable on Windows 11. It is a single
file, `ddraw.dll`, that sits next to the game, recognises which of the two it is, and:

- draws the graphics with OpenGL, at your monitor's resolution
- fixes the game clock, which breaks the physics on modern PCs
- limits the frame rate to 60 fps
- maps the mouse correctly to the game's screen
- shows missions in widescreen, with the instruments at the real screen edges (menus are 4:3 pictures and stay 4:3)
- runs borderless, fullscreen or in a window, and makes Alt+Tab work

No game files are included. You need your own copy of each game.

> **Game versions used:** the wrapper was developed and tested on
>
> - MechWarrior 3 with the official **1.2 patch** and the **Fix and No-CD patch for 1.2**
> - Pirate's Moon **1.0**, as installed from the disc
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
5. Insert the game's disc or mount your disc image. MechWarrior 3 with the No-CD patch starts without it.
6. Start `Mech3.exe`.

If you have both games, do this for each folder. The files are the same.

To check that it is working, open `mw3wrap.log`, which appears in the same folder. The first line should say
`MW3 wrapper loaded`.

**To uninstall,** delete `ddraw.dll`, `mw3wrap.ini` and `mw3wrap.log` from the game folder.

## Settings

Edit `mw3wrap.ini` in Notepad and restart the game.

| Setting | Default | What it does |
| --- | --- | --- |
| `MaxFPS` | `60` | Frame rate limit. Higher values are untested and may upset the physics. `0` = no limit |
| `FixClock` | `1` | Uses the corrected game clock. Leave this on |
| `VSync` | `0` | `1` = sync to the monitor |
| `RenderScale` | `0` | 3D detail. `0` = match the monitor, `1` = original, up to `8` |
| `DisplayMode` | `borderless` | `borderless`, `fullscreen` or `windowed`, see below |
| `Widescreen` | `1` | `1` = missions fill a wide monitor and show more at the sides, `0` = always 4:3 |
| `Stretch` | `0` | `1` = stretch the 4:3 menus to fill the screen |
| `Mipmaps` | `1` | Smoother distant textures |
| `Anisotropy` | `8` | Sharper textures at an angle. `1` = off |
| `ConfineMouse` | `1` | Keeps the mouse inside the game |
| `Log` | `1` | Writes `mw3wrap.log` |
| `DebugShotSeconds` | `0` | Saves a picture every N seconds, for bug reports. `0` = off |

### Display modes

Press **Alt+Enter** at any time to switch to a window and back.

- **`borderless`** fills the screen. It minimises when you switch to another program, or stays in view if you
  have more than one monitor.
- **`fullscreen`** is similar, but always minimises and lets the graphics driver take over the display. With
  Windows HDR on, the colours can differ from the other modes and the screen can flash black when you switch.
- **`windowed`** is a normal window you can resize. Its position is saved in `mw3wrap.ini` as `WindowRect`.

## Troubleshooting

- **No `mw3wrap.log` appears:** `ddraw.dll` is not in the same folder as `Mech3.exe`, `Log` is set to `0`, or
  Windows does not let the game write to that folder.
- **Message about OpenGL 3.3:** update your graphics driver.
- **Antivirus warning:** the DLL is not signed, so some programs may flag it. You can build it yourself from
  the source instead.
- **No music:** the game plays its music from the CD, and some disc images do not include the audio tracks.
- **Colours look pale with Windows HDR on:** the game has no HDR, so Windows converts its colours. Turn HDR off
  with Win+Alt+B, or adjust the SDR brightness in the Windows HDR settings.
- **Missions are still 4:3:** widescreen needs one of the game versions listed above and a wide monitor.
  `mw3wrap.log` says which game was recognised and whether widescreen is on.
- **Pirate's Moon asks for DirectX 7:** you do not need to install it. Check that the newest `ddraw.dll` from this
  repository is in the Pirate's Moon folder.
- **Anything else:** open an issue, say what you were doing, and attach `mw3wrap.log`. Copy the log before you
  start the game again, because it is overwritten each time.

## What has been tested

| Works | Not tested yet |
| --- | --- |
| Both games: menus, Instant Action, mouse, keyboard, widescreen at 3440x1440, borderless, windowed, Alt+Tab, Windows HDR on and off | `DisplayMode=fullscreen`, more than one monitor, other widescreen shapes, movies, campaign, multiplayer, joysticks, changing the resolution in the game's options |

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
- **Input:** DirectInput still works on Windows 11. The wrapper reconnects devices after the game loses focus.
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

| File | Purpose |
| --- | --- |
| `src/common.h` | Shared declarations and settings |
| `src/ddraw.cpp` | DirectDraw and Direct3D objects the game talks to |
| `src/gl.cpp` | OpenGL renderer |
| `src/hooks.cpp` | Startup, settings, clock, frame cap, window, mouse, input, fonts |
| `src/game.cpp` | Recognises the game; widescreen missions: video modes, field of view, instrument positions |
| `src/ddraw.def` | Names the DLL exports |
| `test/smoke.cpp` | Pixel test for the DLL (written, but not run successfully yet) |
| `build.bat` | Builds `build/ddraw.dll` |
| `mw3wrap.ini` | Default settings |
| `.gitignore` | Keeps compiled output and game files out of the repository |
| `LICENSE` | MIT license |

## License

MIT, see `LICENSE`. It covers the wrapper only. MechWarrior 3 belongs to its respective owners.

Written with [Claude Code](https://claude.com/claude-code).
