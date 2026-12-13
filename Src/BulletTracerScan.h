#pragma once

// Where BulletTracer finds the game's code it hooks, in whatever build of the game is running.
// Checked on game builds 3.290.1.0, 3.300.0.0 and 3.300.1.0 by the tests (tests/scan_tests.cpp).

#include "GameScan.h"

namespace BulletTracerScan {

// ZHM5Projectile: the interface 0x18 into the object, whose slot 25 sets a new shot up.
inline constexpr int kSetUpSlot = 25;

// The first 48 bytes of that set-up, the same in every build checked. If they ever change, the offsets the
// mod reads (+0xc ammo type, +0xf8 position) may have changed too, so the mod stays off.
inline constexpr const char* kSetUpStart =
    "48 8b c4 53 55 57 48 81 ec a0 00 00 00 4c 8b 02 33 ff 48 89 70 10 48 8b d9 4c 89 60 18 "
    "48 8b f2 4c 89 70 e0 4c 89 78 d8 0f 29 70 c8 41 8b 00 f3";

struct Addresses {
    uintptr_t ProjectileVTable = 0;
    uintptr_t SetUp = 0;
};

// Fills p_Out; nullptr when everything was found, otherwise what was not.
inline const char* Resolve(const GameScan::Image& p_Image, Addresses& p_Out) {
    p_Out = {};

    if (!p_Image) {
        return "the game's image";
    }

    p_Out.ProjectileVTable = GameScan::FindVTable(p_Image, ".?AVZHM5Projectile@@", 0x18);
    if (!p_Out.ProjectileVTable) return "ZHM5Projectile";

    const uintptr_t s_SetUp = GameScan::Read<uintptr_t>(p_Out.ProjectileVTable + kSetUpSlot * sizeof(void*));
    bool s_InCode = false;

    for (const auto& s_Section : p_Image.Sections) {
        s_InCode = s_InCode || (s_Section.Code && s_SetUp >= s_Section.Start && s_SetUp + 48 <= s_Section.End);
    }

    if (!s_InCode || !GameScan::MatchAt(s_SetUp, GameScan::ParsePattern(kSetUpStart))) {
        p_Out = {};
        return "the projectile's set-up";
    }

    p_Out.SetUp = s_SetUp;
    return nullptr;
}

} // namespace BulletTracerScan
