# Regression tests

From the repository root, with Python 3 and a GCC/Clang-compatible C++17 compiler:

```sh
python3 tests/run_tests.py
```

For Clang with AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
CXX=clang++ CXXFLAGS='-fsanitize=address,undefined -g' python3 tests/run_tests.py
```

With MSVC, from a Developer Command Prompt for x64:

```bat
set CXX=cl
python tests\run_tests.py
```

The runner extracts the current type definitions, constants, and affected method bodies from `Src/` into
a temporary C++ harness. The production logic is not copied into the tests. Engine entities, position and
ammo-type reads, the game's own projectile set-up, and frame-callback removal are test doubles because the SDK
and Windows game cannot run on every test host. Generated files and binaries are removed after the run.
Compilation errors or failed checks return nonzero.

Coverage includes classification by ammo type (every dart type, every other value, shots that never move,
bullets stopped within one frame), projectile invalidation, address reuse during play, pause and within one
frame, history limits, deactivation/deletion order of the ammo override on unload and on unticking **Enabled**,
repeated disabled frames, and re-enabling. These checks cannot validate vtable addresses, the offsets read from
the game's projectile, the Windows SEH position reader, engine threading, or the game's entity/ability
implementation.

Before release, build the DLL against ZHMModSDK 4.2.1 on Windows and check in HITMAN 3.290.1:

1. Enable infinite ammo, then disable BulletTracer through the SDK Mods list. Ammo should return to normal
   when no other mod or game mechanic provides infinite ammo. Re-enable BulletTracer and repeat.
2. Repeat with infinite ammo already off, then with a mission restart and a level change.
3. Enable infinite ammo, then untick **Enabled** in the mod's window. Ammo should return to normal at once and
   the **Infinite ammo** checkbox should be greyed out. Tick **Enabled** again: ammo stays normal.
4. Fire darts (tranquilizer and emetic) at nearby and distant surfaces, also point-blank. In default darts-only
   mode every one counts under "Darts seen" and its line remains visible.
5. Fire bullets with the muzzle close to a wall, and from a distance. Each counts under "Other shots" and none is
   drawn in darts-only mode. Let NPCs shoot too: their shots are other shots.
6. Fire successive shots while earlier traces are still active. Previous lines must not jump to the next shot.
7. Pause/resume through FreeCam during flight. The trace should resume without a false landing or extra segment.
8. Check normal bullets with Trace all shots both off and on, and check both depth-rendering modes.
9. With the SDK's Player mod loaded, turn its super accuracy on and repeat 4 and 5: both mods keep working.
