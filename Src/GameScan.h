#pragma once

// GameScan: finds the game's addresses when the mod starts, so that a game update which only moves code and
// data around does not break the mod.
//  - A class's vtable is found by its RTTI name (".?AVZHM5Projectile@@"): the name sits in a TypeDescriptor,
//    a CompleteObjectLocator points to that descriptor (and to itself, by RVA), and the vtable comes right
//    after a pointer to the locator. A class with several bases has one locator per base: the offset
//    of the base in the object tells them apart.
//  - A global is found through an instruction that reads or writes it, matched by a byte pattern whose
//    unknown bytes (the global's own RIP-relative displacement, call targets) are left out.
// Every search must give exactly one result; anything else is a failure and the caller stays off.
// Plain C++, no Windows headers: it works on any memory laid out like a loaded PE image, which is what the
// tests do with copies of the game's executable.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace GameScan {

struct Section {
    uintptr_t Start = 0;
    uintptr_t End = 0;
    bool Code = false;
};

struct Image {
    uintptr_t Base = 0;
    std::vector<Section> Sections;
    explicit operator bool() const { return Base != 0 && !Sections.empty(); }
};

// The sections of a PE image already laid out in memory (a loaded module, or a test's copy of one).
inline Image FromLoaded(const void* p_Base) {
    Image s_Image;
    const auto* s_Bytes = static_cast<const unsigned char*>(p_Base);

    if (!s_Bytes || s_Bytes[0] != 'M' || s_Bytes[1] != 'Z') {
        return s_Image;
    }

    uint32_t s_PeOffset = 0;
    memcpy(&s_PeOffset, s_Bytes + 0x3c, 4);

    if (s_PeOffset == 0 || s_PeOffset > 0x1000 || memcmp(s_Bytes + s_PeOffset, "PE\0\0", 4) != 0) {
        return s_Image;
    }

    uint16_t s_Count = 0, s_OptionalSize = 0;
    memcpy(&s_Count, s_Bytes + s_PeOffset + 6, 2);
    memcpy(&s_OptionalSize, s_Bytes + s_PeOffset + 20, 2);
    const unsigned char* s_Header = s_Bytes + s_PeOffset + 24 + s_OptionalSize;

    for (uint16_t i = 0; i < s_Count; ++i, s_Header += 40) {
        uint32_t s_VirtualSize = 0, s_VirtualAddress = 0, s_Flags = 0;
        memcpy(&s_VirtualSize, s_Header + 8, 4);
        memcpy(&s_VirtualAddress, s_Header + 12, 4);
        memcpy(&s_Flags, s_Header + 36, 4);

        constexpr uint32_t kExecute = 0x20000000, kRead = 0x40000000, kDiscardable = 0x02000000;

        if (!(s_Flags & kRead) || (s_Flags & kDiscardable) || s_VirtualSize == 0) {
            continue;
        }

        Section s_Section;
        s_Section.Start = reinterpret_cast<uintptr_t>(s_Bytes) + s_VirtualAddress;
        s_Section.End = s_Section.Start + s_VirtualSize;
        s_Section.Code = (s_Flags & kExecute) != 0;
        s_Image.Sections.push_back(s_Section);
    }

    s_Image.Base = reinterpret_cast<uintptr_t>(s_Bytes);
    return s_Image;
}

template <typename T>
T Read(uintptr_t p_Address) {
    T s_Value {};
    memcpy(&s_Value, reinterpret_cast<const void*>(p_Address), sizeof(T));
    return s_Value;
}

// The vtable of a class, by its RTTI name, for the base found p_BaseOffset bytes into the object (0 for the
// primary one). 0 if there is none or more than one.
inline uintptr_t FindVTable(const Image& p_Image, std::string_view p_RttiName, uint32_t p_BaseOffset = 0) {
    if (!p_Image || p_RttiName.empty()) {
        return 0;
    }

    // 1. The TypeDescriptor: its name (with the terminating zero) starts 16 bytes in.
    std::vector<uint32_t> s_Descriptors;

    for (const auto& s_Section : p_Image.Sections) {
        if (s_Section.Code || s_Section.End - s_Section.Start < p_RttiName.size() + 1) {
            continue;
        }

        const auto* s_Data = reinterpret_cast<const char*>(s_Section.Start);
        const size_t s_Size = s_Section.End - s_Section.Start;

        for (size_t i = 16; i + p_RttiName.size() + 1 <= s_Size;) {
            const void* s_Hit = memchr(s_Data + i, p_RttiName[0], s_Size - p_RttiName.size() - i);

            if (!s_Hit) {
                break;
            }

            i = static_cast<size_t>(static_cast<const char*>(s_Hit) - s_Data);

            if (i >= 16 && memcmp(s_Data + i, p_RttiName.data(), p_RttiName.size()) == 0 &&
                s_Data[i + p_RttiName.size()] == '\0') {
                s_Descriptors.push_back(static_cast<uint32_t>(s_Section.Start + i - 16 - p_Image.Base));
            }

            ++i;
        }
    }

    if (s_Descriptors.empty()) {
        return 0;
    }

    auto s_IsDescriptor = [&](uint32_t p_Rva) {
        for (const uint32_t s_Rva : s_Descriptors) {
            if (s_Rva == p_Rva) return true;
        }
        return false;
    };

    // 2. The CompleteObjectLocator (x64): signature 1, base offset, ctor-displacement offset, then RVAs of the
    //    TypeDescriptor, the class hierarchy and itself.
    uintptr_t s_Locator = 0;

    for (const auto& s_Section : p_Image.Sections) {
        if (s_Section.Code) {
            continue;
        }

        for (uintptr_t a = (s_Section.Start + 3) & ~uintptr_t(3); a + 24 <= s_Section.End; a += 4) {
            if (Read<uint32_t>(a) != 1 || Read<uint32_t>(a + 4) != p_BaseOffset ||
                Read<uint32_t>(a + 20) != a - p_Image.Base || !s_IsDescriptor(Read<uint32_t>(a + 12))) {
                continue;
            }

            if (s_Locator) {
                return 0;
            }

            s_Locator = a;
        }
    }

    if (!s_Locator) {
        return 0;
    }

    // 3. The vtable follows a pointer to the locator.
    uintptr_t s_VTable = 0;

    for (const auto& s_Section : p_Image.Sections) {
        if (s_Section.Code) {
            continue;
        }

        for (uintptr_t a = (s_Section.Start + 7) & ~uintptr_t(7); a + 16 <= s_Section.End; a += 8) {
            if (Read<uint64_t>(a) != s_Locator) {
                continue;
            }

            if (s_VTable) {
                return 0;
            }

            s_VTable = a + 8;
        }
    }

    return s_VTable;
}

// A pattern as text: two hex digits per byte, "??" for a byte that may be anything, spaces ignored.
struct Pattern {
    std::vector<uint8_t> Bytes;
    std::vector<bool> Known;
};

inline Pattern ParsePattern(std::string_view p_Text) {
    Pattern s_Pattern;
    auto s_Hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };

    for (size_t i = 0; i + 1 < p_Text.size();) {
        if (p_Text[i] == ' ') {
            ++i;
            continue;
        }

        if (p_Text[i] == '?' && p_Text[i + 1] == '?') {
            s_Pattern.Bytes.push_back(0);
            s_Pattern.Known.push_back(false);
        }
        else {
            const int s_High = s_Hex(p_Text[i]), s_Low = s_Hex(p_Text[i + 1]);

            if (s_High < 0 || s_Low < 0) {
                return {};
            }

            s_Pattern.Bytes.push_back(static_cast<uint8_t>(s_High * 16 + s_Low));
            s_Pattern.Known.push_back(true);
        }

        i += 2;
    }

    return s_Pattern;
}

inline bool MatchAt(uintptr_t p_Address, const Pattern& p_Pattern) {
    const auto* s_Data = reinterpret_cast<const uint8_t*>(p_Address);

    for (size_t i = 0; i < p_Pattern.Bytes.size(); ++i) {
        if (p_Pattern.Known[i] && s_Data[i] != p_Pattern.Bytes[i]) {
            return false;
        }
    }

    return !p_Pattern.Bytes.empty();
}

// The only place in the game's code where the pattern matches; 0 if none or more than one.
inline uintptr_t FindUnique(const Image& p_Image, const Pattern& p_Pattern) {
    if (!p_Image || p_Pattern.Bytes.empty() || !p_Pattern.Known[0]) {
        return 0;
    }

    uintptr_t s_Found = 0;

    for (const auto& s_Section : p_Image.Sections) {
        if (!s_Section.Code || s_Section.End - s_Section.Start < p_Pattern.Bytes.size()) {
            continue;
        }

        const auto* s_Data = reinterpret_cast<const uint8_t*>(s_Section.Start);
        const size_t s_Last = s_Section.End - s_Section.Start - p_Pattern.Bytes.size();

        for (size_t i = 0; i <= s_Last;) {
            const void* s_Hit = memchr(s_Data + i, p_Pattern.Bytes[0], s_Last - i + 1);

            if (!s_Hit) {
                break;
            }

            i = static_cast<size_t>(static_cast<const uint8_t*>(s_Hit) - s_Data);

            if (MatchAt(s_Section.Start + i, p_Pattern)) {
                if (s_Found) {
                    return 0;
                }

                s_Found = s_Section.Start + i;
            }

            ++i;
        }
    }

    return s_Found;
}

// A global read or written by an instruction inside a pattern: p_DispAt is where the instruction's 32-bit
// RIP-relative displacement starts in the pattern, and the instruction ends right after it.
struct GlobalPattern {
    const char* Text;
    size_t DispAt;
};

// Each pattern that matches exactly once gives an address; all those that match must agree. 0 if none
// matches, or if two disagree.
inline uintptr_t FindGlobal(const Image& p_Image, const GlobalPattern* p_Patterns, size_t p_Count) {
    uintptr_t s_Global = 0;

    for (size_t i = 0; i < p_Count; ++i) {
        const Pattern s_Pattern = ParsePattern(p_Patterns[i].Text);
        const uintptr_t s_At = FindUnique(p_Image, s_Pattern);

        if (!s_At) {
            continue;
        }

        const uintptr_t s_Disp = s_At + p_Patterns[i].DispAt;
        const uintptr_t s_Address = s_Disp + 4 + static_cast<intptr_t>(Read<int32_t>(s_Disp));

        if (s_Global && s_Global != s_Address) {
            return 0;
        }

        s_Global = s_Address;
    }

    return s_Global;
}

} // namespace GameScan
