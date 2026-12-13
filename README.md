# Bullet Tracer

A [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) mod for **HITMAN World of Assassination** that draws a 3D line
along the path of every shot.

Darts (Sieker, tranquilizer pistol and the like) are real projectiles that fly at about
50 m/s and drop with distance. Bullet Tracer shows exactly where they went, so you can see the arc and learn to aim
at long range.

## Features

- A line for every dart fired, retained until cleared or evicted by the history limits.
- **Trace all shots including bullets**: off (default) draws only darts; on draws every shot the game fires as a projectile.
- **Use depth rendering**: lines hidden behind walls (on) or always visible on top (off).
- **Infinite ammo** toggle, to practice without reloading. Its override is removed when you untick it, untick **Enabled**, unload the mod through the SDK Mods list, restart the mission or load a new level. Only the mod's own override is removed: infinite ammo given by another mod is left alone.
- Line color, a **Clear the lines** button, and an optional window that stays visible with the mod menu closed.
- Works with FreeCam

## Requirements

- HITMAN World of Assassination (tested on version 3.300.1, Steam). From 1.1.0 the mod finds the game code it needs by itself when the game starts, so game updates that only move code around no longer break it; its address search is also checked on 3.290.1 and 3.300.0.
- [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK/releases) 4.2.1.

## Install

1. Install ZHMModSDK.
2. Copy `Retail/mods/BulletTracer.dll` from the zip into `HITMAN 3/Retail/mods/`.
3. Start the game, open the SDK menu (`~` key), click **MODS**, tick **BulletTracer** and press **OK**.
4. In the SDK menu bar click **BULLET TRACER** to open the window.

**Uninstall:** disable it in the Mods list, or delete `BulletTracer.dll` (and `bullettracer.ini`, its settings) from
`Retail/mods/`.

## How it works

Each shot in the game is a `ZHM5Projectile`. The mod swaps one method of that class (the one that sets a new shot
up) for its own, which calls the original and notes the projectile's address and its ammo type. From then on the
mod reads the projectile's position every frame and adds it to the line, until the projectile stops moving.

No game addresses are written in the mod. When the game starts, it finds the projectile class by its name (the
game keeps the names of its C++ classes) and checks that the method it swaps starts exactly as the one it was
written for. If either check fails, the mod stays off.

Darts and bullets are told apart by ammo type. When a weapon fires, the game asks it for its ammo type and stores
the answer in the projectile it sets up; the mod reads it from there. Tranquilizer, emetic and cure dart ammo
are darts, everything else is another shot. How far or how fast the shot is seen to travel plays no part: a bullet
stopped by a wall right in front of the gun moves as little in a frame as a dart does.

## Troubleshooting

- **The window says "Not active: the game's projectile code was not recognised in this build"**: a game update
  changed the code the mod hooks itself, not just its place. The mod turns itself off instead of patching the
  wrong code; it needs an update. The SDK log says what was not found.
- **"Darts seen" goes up but no line appears**: check that **Enabled** is ticked and the line color is not
  transparent.
- The SDK log is `HITMAN 3/Retail/ZHMModLoader.log`.

## Building from source

The mod is built inside the ZHMModSDK source tree:

1. Clone [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) and follow its build instructions.
2. Copy this repository's `CMakeLists.txt` and `Src/` into `Mods/BulletTracer/` of the SDK.
3. Add `BulletTracer` to the `set(MODS ...)` list in the SDK's root `CMakeLists.txt`.
4. Build the `BulletTracer` target (`cmake --preset x64-Release`, then
   `cmake --build _build/x64-Release --target BulletTracer`).

## Regression tests

Run `python3 tests/run_tests.py` with Python 3 and a C++17 compiler: GCC or Clang available as `c++` (or set
`CXX`), or MSVC with `CXX=cl` from a Developer Command Prompt. These portable tests exercise the production
tracing, classification and cleanup methods with simulated game objects, and the address search on a made-up
executable image and, if you point them at copies of the game's executable (`HITMAN3_EXES`), on real game builds.
They do not replace a Windows DLL build or in-game validation. See [tests/README.md](tests/README.md).

## Credits

- [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) by Orfeas Zafeiris. The infinite ammo follows the way the SDK's
  Player mod does it.
- Made by Fra47. The code was written with Claude Code ( Opus 5.5), with the game's internals
  studied in Ghidra and checked in game.

## License

GPL-3.0, the same license as ZHMModSDK. See `LICENSE`.

### Trace history limits

History is limited to 500 shots and 100,000 sampled points across all shots, including hidden traces.
The oldest completed traces are removed first. If active traces alone exceed a limit, the oldest active
traces are removed too. This bounds retained geometry and drawing work; it is not an exact byte limit.
