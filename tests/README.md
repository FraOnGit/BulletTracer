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

A compiler path with spaces goes in double quotes (`set CXX="C:\Program Files\LLVM\bin\clang++.exe"`).
A run that does not finish within two minutes counts as failed.

The runner extracts the current type definitions, constants, and affected method bodies from `Src/` into
a temporary C++ harness. The production logic is not copied into the tests. Engine entities, position and
ammo-type reads, the game's own projectile set-up, 47, and frame-callback removal are test doubles because the
SDK and Windows game cannot run on every test host. The cripple-box double behaves as the game's boxes were
read to behave: activating or deactivating one recomputes 47's ammo from the active boxes, deleting one does
not. Generated files and binaries are removed after the run. Compilation errors or failed checks return nonzero.

Coverage includes classification by ammo type (every dart type, every other value, shots that never move,
bullets stopped within one frame), projectile invalidation, address reuse during play, pause and within one
frame, history limits, the frame update with the mod enabled, disabled and paused, ticking and unticking
**Infinite ammo** (also with no scene to make the box in, with no 47, and with ammo left infinite by something
else),
deactivation/deletion order of the ammo override on unload, on a scene change and on unticking **Enabled**,
another mod's override being left alone, repeated disabled frames, re-enabling, and that everything touching
the box takes its mutex.

Not compiled into the harness, so not covered: the window (`OnDrawUI`, which only calls `OnEnabledChanged` and
`SetInfiniteAmmo` and greys the control out), installing and removing the vtable hook, creating the box
entity, and the two readers of the projectile's memory. These checks also cannot validate the offsets read
from the game's projectile, the Windows SEH position reader, the engine's real threading, or the game's
entity/ability implementation.

## Address search

After the regression tests the runner builds `tests/scan_tests.cpp`, which includes `Src/GameScan.h` and
`Src/BulletTracerScan.h` as they are. It first checks the search on a small made-up executable image: a vtable
found by RTTI name and base offset, a global found through a byte pattern, and every way the search must give
up (a name that is not there, two candidates, patterns that disagree, a slot 25 that is not the known set-up).

Then, for each game executable listed in `HITMAN3_EXES` (`version=path` entries separated by `;`, version as
the tests know it: `3.2xx` for the build before 3.290.1, `3.290.1.0`, `3.300.0.0`, `3.300.1.0`), it lays the
file out and relocates it as Windows loads it, runs the mod's real search on it, and compares what it finds
with the addresses read in Ghidra for that build. Without `HITMAN3_EXES` only the made-up image is tested.

```bat
set HITMAN3_EXES=3.300.1.0=C:\copies\HITMAN3-3.300.1.0.exe;3.300.0.0=C:\copies\HITMAN3-3.300.0.0.exe
```

Use copies of the executable, not the one the game is running from.

## In game

Before release, build the DLL against ZHMModSDK 4.2.1 on Windows and check in HITMAN 3.300.1:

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
10. Another mod's infinite ammo is left alone, with the SDK's Player mod. BulletTracer's **Infinite ammo**
    checkbox shows the game's state: when the ammo is already infinite it is drawn ticked, and a click unticks
    it instead of giving BulletTracer an override of its own. So the order below matters. The tests cover this
    only against a model of the game's rule (ammo is recomputed from the boxes still active), not against the
    game.
    1. Start with normal ammo: both mods' infinite-ammo checkboxes drawn unticked, BulletTracer **Enabled**.
    2. Tick BulletTracer's **Infinite ammo** and fire past a full magazine: the ammo must already be infinite
       and the checkbox still ticked (if not, BulletTracer's own override failed and the rest of the step tests
       nothing). Then tick the Player mod's. Untick **Enabled** in BulletTracer's window: the ammo must stay
       infinite.
    3. Back to normal: tick **Enabled** again, then untick the Player mod's infinite ammo. The ammo is expected
       to stay infinite, because that mod deletes its box without deactivating it; this is not a BulletTracer
       failure. Untick BulletTracer's **Infinite ammo**, drawn ticked because it shows the game's state: the
       ammo is normal again.
    4. Tick BulletTracer's **Infinite ammo** again and check, as in 2, that it alone makes the ammo infinite;
       then tick the Player mod's. Unload BulletTracer through the SDK Mods list: the ammo must stay infinite.
       Load BulletTracer again and open its window: **Enabled** is already ticked, as it was saved. Go back to
       normal as in 3, without touching **Enabled**.
