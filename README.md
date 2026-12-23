# MechWarrior 3 wrapper for Windows 11

`ddraw.dll` next to `Mech3.exe` replaces DirectDraw 4 / Direct3D 3 with OpenGL 3.3.
Settings are in `mw3wrap.ini`, messages in `mw3wrap.log`. To uninstall, delete those three files.

- **Graphics** (`src/ddraw.cpp`, `src/gl.cpp`): the 3D scene is drawn at monitor resolution. When the
  CPU draws on the back buffer, only the pixels it changed are copied over the 3D picture.
- **Clock** (`src/hooks.cpp`): the game keeps `GetTickCount()*0.001` in a 32-bit float, so its time step
  gets coarser the longer Windows has been up (0.125 s after about 12 days). The wrapper
  counts from game start instead, with a precise timer, and caps the frame rate.
- **Input**: DirectInput still works on Windows 11. The wrapper re-acquires devices after a focus
  change and maps the mouse from the monitor to the game's resolution.

Build: run `build.bat` (Visual Studio C++ tools). `test/smoke.cpp` is a pixel test for the DLL.

## Install

You need your own copy of MechWarrior 3 (tested with version 1.2). No game files are included here.

1. Build `ddraw.dll`, or take it from a release.
2. Copy `ddraw.dll` and `mw3wrap.ini` next to `Mech3.exe`.
3. Start `Mech3.exe`.

Tested: menus and Instant Action. Not tested yet: movies, campaign, multiplayer, joysticks.

## Files

| File | Purpose |
| --- | --- |
| `src/common.h` | Shared declarations and settings |
| `src/ddraw.cpp` | DirectDraw and Direct3D objects the game talks to |
| `src/gl.cpp` | OpenGL renderer |
| `src/hooks.cpp` | Startup, settings, clock, frame cap, window, mouse, input, fonts |
| `src/ddraw.def` | Names the DLL exports |
| `test/smoke.cpp` | Pixel test for the DLL |
| `build.bat` | Builds `build/ddraw.dll` |
| `mw3wrap.ini` | Default settings, copied next to the game |
| `.gitignore` | Keeps compiled output and game files out of the repository |
| `LICENSE` | MIT license |

## License

MIT, see `LICENSE`. It covers the wrapper only. MechWarrior 3 belongs to its respective owners.
