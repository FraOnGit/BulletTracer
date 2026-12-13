// Tests for BulletTracer's address search (Src/GameScan.h, Src/BulletTracerScan.h), without the game.
//  1. GameScan on a small made-up PE image: vtables by RTTI name, globals by pattern, and every failure case.
//  2. Optional: the real search on copies of the game's executable, laid out and relocated as Windows loads
//     it, checked against the addresses read in Ghidra for that build:
//         scan_tests --exe 3.300.1.0 <path to HITMAN3.exe> [--exe <version> <path> ...]
// Exit code 0 when every check passed.

#include "BulletTracerScan.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

int g_Failures = 0;
int g_Checks = 0;

void Check(bool p_Ok, const std::string& p_What) {
    ++g_Checks;
    if (!p_Ok) {
        ++g_Failures;
        std::cout << "FAIL " << p_What << "\n";
    }
}

template <typename T>
void Put(std::vector<uint8_t>& p_Buf, size_t p_At, T p_Value) {
    memcpy(p_Buf.data() + p_At, &p_Value, sizeof(T));
}

// A minimal PE image: headers, one code section at 0x1000 and one data section at 0x2000 (0x3000 long).
struct FakeImage {
    std::vector<uint8_t> Bytes = std::vector<uint8_t>(0x5000, 0xcc);

    FakeImage() {
        memset(Bytes.data(), 0, 0x1000);
        memset(Bytes.data() + 0x2000, 0, 0x3000);
        Bytes[0] = 'M';
        Bytes[1] = 'Z';
        Put<uint32_t>(Bytes, 0x3c, 0x80);
        memcpy(Bytes.data() + 0x80, "PE\0\0", 4);
        Put<uint16_t>(Bytes, 0x80 + 6, 2);
        Put<uint16_t>(Bytes, 0x80 + 20, 0xf0);
        const size_t s_Table = 0x80 + 24 + 0xf0;
        Section(s_Table, ".text", 0x1000, 0x1000, 0x60000020);
        Section(s_Table + 40, ".rdata", 0x2000, 0x3000, 0x40000040);
    }

    void Section(size_t p_At, const char* p_Name, uint32_t p_Va, uint32_t p_Size, uint32_t p_Flags) {
        memcpy(Bytes.data() + p_At, p_Name, strlen(p_Name));
        Put<uint32_t>(Bytes, p_At + 8, p_Size);
        Put<uint32_t>(Bytes, p_At + 12, p_Va);
        Put<uint32_t>(Bytes, p_At + 36, p_Flags);
    }

    uintptr_t Base() const { return reinterpret_cast<uintptr_t>(Bytes.data()); }

    // A class: TypeDescriptor with its name, and one locator + vtable per base offset given.
    void Class(uint32_t p_Td, const char* p_Name, uint32_t p_Locator, uint32_t p_Offset, uint32_t p_VTableMeta) {
        memcpy(Bytes.data() + p_Td + 16, p_Name, strlen(p_Name) + 1);
        Locator(p_Locator, p_Td, p_Offset);
        Put<uint64_t>(Bytes, p_VTableMeta, Base() + p_Locator);
    }

    void Locator(uint32_t p_At, uint32_t p_Td, uint32_t p_Offset) {
        Put<uint32_t>(Bytes, p_At, 1);
        Put<uint32_t>(Bytes, p_At + 4, p_Offset);
        Put<uint32_t>(Bytes, p_At + 12, p_Td);
        Put<uint32_t>(Bytes, p_At + 20, p_At);
    }

    // "mov rcx,[rip+global]" at p_At, with a marker byte p_Tag before it to tell sites apart.
    void Read(uint32_t p_At, uint8_t p_Tag, uint32_t p_Global) {
        const uint8_t s_Code[] = { 0x90, p_Tag, 0x48, 0x8b, 0x0d };
        memcpy(Bytes.data() + p_At, s_Code, sizeof(s_Code));
        Put<int32_t>(Bytes, p_At + 5, static_cast<int32_t>(p_Global) - static_cast<int32_t>(p_At + 9));
        Bytes[p_At + 9] = 0xc3;
    }
};

void TestSyntheticImage() {
    FakeImage s_Fake;
    s_Fake.Class(0x4000, ".?AVZFoo@@", 0x2100, 0, 0x2200);
    s_Fake.Locator(0x2140, 0x4000, 8);
    Put<uint64_t>(s_Fake.Bytes, 0x2300, s_Fake.Base() + 0x2140);
    s_Fake.Read(0x1100, 0x11, 0x4800);
    s_Fake.Read(0x1200, 0x22, 0x4800);

    const GameScan::Image s_Image = GameScan::FromLoaded(s_Fake.Bytes.data());
    Check(static_cast<bool>(s_Image) && s_Image.Sections.size() == 2, "the image's two sections are read");
    Check(s_Image.Sections[0].Code && !s_Image.Sections[1].Code, "code and data are told apart");

    const uintptr_t b = s_Fake.Base();
    Check(GameScan::FindVTable(s_Image, ".?AVZFoo@@", 0) == b + 0x2208, "a primary vtable is found by name");
    Check(GameScan::FindVTable(s_Image, ".?AVZFoo@@", 8) == b + 0x2308, "a base's vtable is found by offset");
    Check(GameScan::FindVTable(s_Image, ".?AVZFoo@@", 16) == 0, "no vtable for an offset that has none");
    Check(GameScan::FindVTable(s_Image, ".?AVZBar@@", 0) == 0, "no vtable for a name that is not there");
    Check(GameScan::FindVTable(s_Image, ".?AVZFo", 0) == 0, "a name must match whole, up to its zero");

    const GameScan::GlobalPattern s_One[] = { { "11 48 8b 0d ?? ?? ?? ?? c3", 4 } };
    const GameScan::GlobalPattern s_Both[] = { { "11 48 8b 0d ?? ?? ?? ?? c3", 4 }, { "22 48 8b 0d ?? ?? ?? ?? c3", 4 } };
    const GameScan::GlobalPattern s_Twice[] = { { "48 8b 0d ?? ?? ?? ?? c3", 3 } };
    const GameScan::GlobalPattern s_None[] = { { "33 48 8b 0d ?? ?? ?? ?? c3", 4 } };
    Check(GameScan::FindGlobal(s_Image, s_One, 1) == b + 0x4800, "a global is found through its pattern");
    Check(GameScan::FindGlobal(s_Image, s_Both, 2) == b + 0x4800, "two patterns that agree give the global");
    Check(GameScan::FindGlobal(s_Image, s_Twice, 1) == 0, "a pattern matching twice gives nothing");
    Check(GameScan::FindGlobal(s_Image, s_None, 1) == 0, "a pattern matching nowhere gives nothing");

    // Two sites that disagree: the second now reads another global.
    s_Fake.Read(0x1200, 0x22, 0x4900);
    Check(GameScan::FindGlobal(s_Image, s_Both, 2) == 0, "patterns that disagree give nothing");

    // A second locator for the same class and offset: ambiguous.
    s_Fake.Locator(0x2180, 0x4000, 0);
    Check(GameScan::FindVTable(s_Image, ".?AVZFoo@@", 0) == 0, "two locators for one base give nothing");

    Check(GameScan::ParsePattern("4g").Bytes.empty(), "a pattern with a bad digit is refused");
    Check(GameScan::ParsePattern("?? 48").Bytes.size() == 2, "a pattern may start with a wildcard");
    Check(GameScan::FindUnique(s_Image, GameScan::ParsePattern("?? 48")) == 0, "but is never searched");

    BulletTracerScan::Addresses s_Out;
    Check(BulletTracerScan::Resolve(GameScan::Image {}, s_Out) != nullptr, "no image, no addresses");
    Check(BulletTracerScan::Resolve(s_Image, s_Out) != nullptr && s_Out.ProjectileVTable == 0,
          "an image without the game's code gives no addresses");

    // A projectile class whose slot 25 is not the set-up seen in the game: refused.
    FakeImage s_Other;
    s_Other.Class(0x4000, ".?AVZHM5Projectile@@", 0x2100, 0x18, 0x2200);
    Put<uint64_t>(s_Other.Bytes, 0x2208 + 25 * 8, s_Other.Base() + 0x1400);
    const GameScan::Image s_OtherImage = GameScan::FromLoaded(s_Other.Bytes.data());
    Check(BulletTracerScan::Resolve(s_OtherImage, s_Out) != nullptr && s_Out.SetUp == 0,
          "a slot 25 that is not the known set-up is refused");

    // The same with the set-up's known first bytes there: accepted.
    const GameScan::Pattern s_Start = GameScan::ParsePattern(BulletTracerScan::kSetUpStart);
    memcpy(s_Other.Bytes.data() + 0x1400, s_Start.Bytes.data(), s_Start.Bytes.size());
    Check(BulletTracerScan::Resolve(s_OtherImage, s_Out) == nullptr &&
          s_Out.ProjectileVTable == s_Other.Base() + 0x2208 && s_Out.SetUp == s_Other.Base() + 0x1400,
          "the projectile's vtable and set-up are found");

    std::vector<uint8_t> s_NotPe(64, 0);
    Check(!GameScan::FromLoaded(s_NotPe.data()), "memory that is not a PE image is refused");
}

// ---- The real executable ----

struct Expected {
    const char* Version;
    BulletTracerScan::Addresses Ghidra; // As Ghidra sees them, image base 0x140000000.
};

// The addresses the mod used as constants up to 1.0.4, one build each ("3.2xx" is the build before
// 29/10/2026, whose number was not noted).
const Expected kExpected[] = {
    { "3.2xx", { 0x141e1f6a0, 0x1406ebca0 } },
    { "3.290.1.0", { 0x141e3adc0, 0x1406e3ba0 } },
    { "3.300.0.0", { 0x141e40280, 0x1406d9b00 } },
    { "3.300.1.0", { 0x141e42328, 0x1406d9d30 } },
};

// The executable laid out as Windows loads it, relocated to where it landed in memory.
bool Map(const std::string& p_Path, std::vector<uint8_t>& p_Image, uint64_t& p_PreferredBase) {
    std::ifstream s_File(p_Path, std::ios::binary);
    if (!s_File) return false;
    const std::vector<uint8_t> s_Raw((std::istreambuf_iterator<char>(s_File)), std::istreambuf_iterator<char>());
    if (s_Raw.size() < 0x400 || s_Raw[0] != 'M' || s_Raw[1] != 'Z') return false;

    uint32_t s_Pe = 0, s_SizeOfImage = 0, s_SizeOfHeaders = 0;
    uint16_t s_Count = 0, s_OptSize = 0;
    memcpy(&s_Pe, &s_Raw[0x3c], 4);
    memcpy(&s_Count, &s_Raw[s_Pe + 6], 2);
    memcpy(&s_OptSize, &s_Raw[s_Pe + 20], 2);
    const size_t s_Opt = s_Pe + 24;
    memcpy(&p_PreferredBase, &s_Raw[s_Opt + 24], 8);
    memcpy(&s_SizeOfImage, &s_Raw[s_Opt + 56], 4);
    memcpy(&s_SizeOfHeaders, &s_Raw[s_Opt + 60], 4);

    p_Image.assign(s_SizeOfImage, 0);
    memcpy(p_Image.data(), s_Raw.data(), s_SizeOfHeaders);

    for (uint16_t i = 0; i < s_Count; ++i) {
        const size_t s_Header = s_Opt + s_OptSize + 40 * i;
        uint32_t s_Va = 0, s_RawSize = 0, s_RawAt = 0;
        memcpy(&s_Va, &s_Raw[s_Header + 12], 4);
        memcpy(&s_RawSize, &s_Raw[s_Header + 16], 4);
        memcpy(&s_RawAt, &s_Raw[s_Header + 20], 4);
        if (s_RawSize && s_RawAt + s_RawSize <= s_Raw.size() && s_Va + s_RawSize <= s_SizeOfImage) {
            memcpy(p_Image.data() + s_Va, s_Raw.data() + s_RawAt, s_RawSize);
        }
    }

    // Base relocations (data directory 5): every absolute pointer moves by where the image landed.
    uint32_t s_RelocRva = 0, s_RelocSize = 0;
    memcpy(&s_RelocRva, &s_Raw[s_Opt + 112 + 5 * 8], 4);
    memcpy(&s_RelocSize, &s_Raw[s_Opt + 112 + 5 * 8 + 4], 4);
    const uint64_t s_Delta = reinterpret_cast<uint64_t>(p_Image.data()) - p_PreferredBase;

    for (uint32_t s_At = s_RelocRva; s_At + 8 <= s_RelocRva + s_RelocSize;) {
        uint32_t s_Page = 0, s_Block = 0;
        memcpy(&s_Page, &p_Image[s_At], 4);
        memcpy(&s_Block, &p_Image[s_At + 4], 4);
        if (s_Block < 8) break;
        for (uint32_t k = 8; k + 2 <= s_Block; k += 2) {
            uint16_t s_Entry = 0;
            memcpy(&s_Entry, &p_Image[s_At + k], 2);
            if ((s_Entry >> 12) == 10) { // IMAGE_REL_BASED_DIR64
                uint64_t s_Value = 0;
                const size_t s_Where = s_Page + (s_Entry & 0xfff);
                memcpy(&s_Value, &p_Image[s_Where], 8);
                s_Value += s_Delta;
                memcpy(&p_Image[s_Where], &s_Value, 8);
            }
        }
        s_At += s_Block;
    }

    return true;
}

void TestExecutable(const std::string& p_Version, const std::string& p_Path) {
    const Expected* s_Expected = nullptr;
    for (const auto& s_Entry : kExpected) {
        if (p_Version == s_Entry.Version) s_Expected = &s_Entry;
    }
    if (!s_Expected) {
        Check(false, "no expected addresses for game build " + p_Version);
        return;
    }

    std::vector<uint8_t> s_Bytes;
    uint64_t s_Preferred = 0;
    if (!Map(p_Path, s_Bytes, s_Preferred)) {
        Check(false, "could not read " + p_Version + "'s executable");
        return;
    }

    const uintptr_t s_Base = reinterpret_cast<uintptr_t>(s_Bytes.data());
    auto s_Ghidra = [&](uintptr_t p_Address) { return p_Address ? p_Address - s_Base + s_Preferred : 0; };

    BulletTracerScan::Addresses s_Found;
    const char* s_Missing = BulletTracerScan::Resolve(GameScan::FromLoaded(s_Bytes.data()), s_Found);
    const auto& e = s_Expected->Ghidra;
    const std::string v = p_Version + ": ";
    Check(s_Missing == nullptr, v + "everything found" + (s_Missing ? std::string(" (missing ") + s_Missing + ")" : ""));
    Check(s_Ghidra(s_Found.ProjectileVTable) == e.ProjectileVTable, v + "ZHM5Projectile vtable (+0x18)");
    Check(s_Ghidra(s_Found.SetUp) == e.SetUp, v + "the projectile's set-up (slot 25)");    std::cout << "game " << p_Version << " checked\n";
}

} // namespace

int main(int argc, char** argv) {
    TestSyntheticImage();

    for (int i = 1; i + 2 < argc; i += 3) {
        if (std::string(argv[i]) == "--exe") {
            TestExecutable(argv[i + 1], argv[i + 2]);
        }
    }

    std::cout << (g_Failures ? "FAILED " : "PASSED ") << g_Checks - g_Failures << "/" << g_Checks << " checks\n";
    return g_Failures ? 1 : 0;
}
