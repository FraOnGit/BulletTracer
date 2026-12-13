# Changelog

## 1.1.0

- Works with the game update 3.300.1 (ZHMModSDK still 4.2.1).
- No more game addresses in the mod: when the game starts it finds the projectile class by its RTTI name and
  checks the method it hooks by its first bytes, so updates that only move the game's code around no longer need
  a new version. The search was checked on four game builds (the one before 3.290.1, 3.290.1, 3.300.0, 3.300.1).
- Address-search tests (`tests/scan_tests.cpp`), run by `tests/run_tests.py`: on a made-up executable image,
  and on real game executables when `HITMAN3_EXES` lists them.

## 1.0.3

- Works with the game update 3.300.0 (ZHMModSDK still 4.2.1). The update moved the game code the mod hooks, so
  1.0.2 stayed off ("Not active") on the new version.

- Fixed: a bullet fired at a wall right in front of the gun was counted and drawn as a dart. Darts are now
  recognized by the ammo type the game stores in each projectile (tranquilizer, emetic and cure darts), no longer
  by measured speed: a bullet stopped within one frame travels as little as a dart does. A dart that hits
  something at once is still a dart.
- Unticking **Enabled** now also removes the mod's infinite ammo, at once, and ticking it again does not bring it
  back. The **Infinite ammo** checkbox is greyed out while the mod is not enabled.
- A shot still in the air when the mod is disabled ends there, instead of being picked up again later.
- Bound trace history to 500 shots and 100,000 points, evicting oldest completed traces first.
- Remove the mod's infinite-ammo override when the mod is unloaded.
- Finish an old trace before sampling a projectile that has been reused for another shot.
- Add the SDK crosshair menu icon, clarify depth rendering, and rename the all-shots checkbox.
- Add portable regression tests for tracing, classification and ammo cleanup; they also run with MSVC.

## 1.0.2

- Works with the game update 3.290.1 and ZHMModSDK 4.2.1. The update moved the game code the mod hooks, so 1.0.1
  stayed off ("Not active") on the new version.
- The DLL no longer contains the folder it was built in.

## 1.0.1

- Fixed: restarting the mission with infinite ammo on left the ammo infinite, with no way to turn it off.
  Infinite ammo now turns off on every restart or level change.
- The **Infinite ammo** checkbox shows the game's actual state: ammo left infinite by something else (such as an
  older version, or another mod) shows as ticked and can be turned off by unticking it.

## 1.0.0

First release.

- Traces darts (or every shot, with **Trace all shots**), with depth rendering, line color and **Clear the lines**.
- Infinite ammo toggle.
- Darts keep being traced after pausing and resuming the game in FreeCam.
