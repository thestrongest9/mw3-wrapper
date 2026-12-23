# MechWarrior 3 wrapper for Windows 11

Makes the original MechWarrior 3 (1999) playable on Windows 11. It is a single file, `ddraw.dll`, that
sits next to the game and:

- draws the graphics with OpenGL, at your monitor's resolution
- fixes the game clock, which breaks the physics on modern PCs
- limits the frame rate to 60 fps
- maps the mouse correctly to the game's screen

No game files are included. You need your own copy of MechWarrior 3.

## Setup

**You need**

- Windows 11
- MechWarrior 3 installed and updated to version 1.2 (the main menu shows `1.2.22.0` in the corner)
- A graphics driver with OpenGL 3.3 or newer

**Steps**

1. Download `ddraw.dll` and `mw3wrap.ini` from this repository's **Releases** page.
2. Open the folder that contains `Mech3.exe`, for example `C:\MicroProse\MechWarrior3`.
3. If there is already a `ddraw.dll` in that folder, move it somewhere safe. It belongs to another wrapper.
4. Copy both downloaded files into the folder. Do **not** put them in `C:\Windows`.
5. Insert your MechWarrior 3 disc or mount your disc image.
6. Start `Mech3.exe`.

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
| `Stretch` | `0` | `0` = original 4:3 picture, `1` = fill the screen |
| `Windowed` | `0` | `1` = run in a window |
| `Mipmaps` | `1` | Smoother distant textures |
| `Anisotropy` | `8` | Sharper textures at an angle. `1` = off |
| `ConfineMouse` | `1` | Keeps the mouse inside the game |
| `Log` | `1` | Writes `mw3wrap.log` |
| `DebugShotSeconds` | `0` | Saves a picture every N seconds, for bug reports. `0` = off |

## Troubleshooting

- **No `mw3wrap.log` appears:** `ddraw.dll` is not in the same folder as `Mech3.exe`, `Log` is set to `0`, or
  Windows does not let the game write to that folder.
- **Message about OpenGL 3.3:** update your graphics driver.
- **Antivirus warning:** the DLL is not signed, so some programs may flag it. You can build it yourself from
  the source instead.
- **No music:** the game plays its music from the CD, and some disc images do not include the audio tracks.
- **Anything else:** open an issue, say what you were doing, and attach `mw3wrap.log`. Copy the log before you
  start the game again, because it is overwritten each time.

## What has been tested

| Works | Not tested yet |
| --- | --- |
| Menus, Instant Action, mouse, keyboard | Movies, campaign, multiplayer, joysticks, alt-tabbing, windowed mode, in-game resolutions above 640x480, Pirate's Moon |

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

| File | Purpose |
| --- | --- |
| `src/common.h` | Shared declarations and settings |
| `src/ddraw.cpp` | DirectDraw and Direct3D objects the game talks to |
| `src/gl.cpp` | OpenGL renderer |
| `src/hooks.cpp` | Startup, settings, clock, frame cap, window, mouse, input, fonts |
| `src/ddraw.def` | Names the DLL exports |
| `test/smoke.cpp` | Pixel test for the DLL (written, but not run successfully yet) |
| `build.bat` | Builds `build/ddraw.dll` |
| `mw3wrap.ini` | Default settings |
| `.gitignore` | Keeps compiled output and game files out of the repository |
| `LICENSE` | MIT license |

## License

MIT, see `LICENSE`. It covers the wrapper only. MechWarrior 3 belongs to its respective owners.

Written with [Claude Code](https://claude.com/claude-code).
