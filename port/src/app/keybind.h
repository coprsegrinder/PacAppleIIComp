// C3 (standardization): the keys that move Pac-Man, chosen by the player. The original game reads four keystrokes (A up, Z down, Ctrl-H left, Ctrl-U right); this table says which PC
// keys the program turns into them. Each direction has two places for a key (a Windows virtual-key code, 0 = none); the usual keys are the four arrow keys. The original's own keys
// (A, Z, Ctrl-H, Ctrl-U) keep working as typed: they are the game's, not the program's. A key given to a direction is not typed to the game any more. Esc, Enter, Space, Backspace, Delete,
// Shift, Ctrl, Alt, the F keys and the digits keep their jobs and cannot be given. Portable: no window code, so it is tested on its own.
#pragma once

#include <array>
#include <cstdio>
#include <string>

namespace pacman::app {

enum class Dir { Up = 0, Down = 1, Left = 2, Right = 3 };
constexpr int kDirs = 4;

struct KeyBindings {
    std::array<std::array<unsigned char, 2>, kDirs> vk{{{0x26, 0}, {0x28, 0}, {0x25, 0}, {0x27, 0}}};   // the arrow keys: Up, Down, Left, Right
    bool operator==(const KeyBindings&) const = default;
};

inline const char* dirTitle(int dir) noexcept {
    static const char* const names[kDirs] = {"UP", "DOWN", "LEFT", "RIGHT"};
    return dir >= 0 && dir < kDirs ? names[dir] : "";
}

// The keystroke the original reads for a direction (the high bit set, as the Apple II keyboard sends).
inline unsigned char keystrokeOf(int dir) noexcept {
    static const unsigned char codes[kDirs] = {0xC1, 0xDA, 0x88, 0x95};
    return dir >= 0 && dir < kDirs ? codes[dir] : 0;
}

inline bool keyReserved(unsigned vk) noexcept {
    return vk == 0x1B || vk == 0x0D || vk == 0x20 || vk == 0x08 || vk == 0x2E || (vk >= 0x10 && vk <= 0x12) || (vk >= 0x70 && vk <= 0x87) || (vk >= 0x30 && vk <= 0x39) || (vk >= 0x60 && vk <= 0x69);
}

inline std::string keyName(unsigned vk) {
    struct Named { unsigned vk; const char* name; };
    static const Named named[] = {{0x09, "TAB"}, {0x14, "CAPS"}, {0x21, "PAGE UP"}, {0x22, "PAGE DOWN"}, {0x23, "END"}, {0x24, "HOME"}, {0x25, "LEFT"}, {0x26, "UP"}, {0x27, "RIGHT"}, {0x28, "DOWN"},
                                  {0x2D, "INSERT"}, {0x6A, "NUM *"}, {0x6B, "NUM +"}, {0x6D, "NUM -"}, {0x6E, "NUM ."}, {0x6F, "NUM /"}, {0xBA, ";"}, {0xBB, "="}, {0xBC, ","}, {0xBD, "-"},
                                  {0xBE, "."}, {0xBF, "/"}, {0xC0, "`"}, {0xDB, "["}, {0xDC, "\\"}, {0xDD, "]"}, {0xDE, "'"}};
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    for (const Named& n : named)
        if (n.vk == vk) return n.name;
    return "VK " + std::to_string(vk & 255);
}

inline unsigned keyFromName(const std::string& name) {   // case does not matter; 0 when unknown
    std::string up;
    for (char c : name) up += static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
    for (unsigned vk = 1; vk < 256; ++vk)
        if (keyName(vk) == up) return vk;
    return 0;
}

inline int directionOf(const KeyBindings& k, unsigned vk) noexcept {
    for (int d = 0; vk != 0 && d < kDirs; ++d)
        if (k.vk[static_cast<std::size_t>(d)][0] == vk || k.vk[static_cast<std::size_t>(d)][1] == vk) return d;
    return -1;
}

// Gives vk to a place; a key that another place has changes places with this one's old key; 0 empties the place. False (nothing changed) for a reserved key or a bad place.
inline bool bindKey(KeyBindings& k, int dir, int slot, unsigned vk) noexcept {
    if (dir < 0 || dir >= kDirs || slot < 0 || slot > 1 || vk > 255 || (vk != 0 && keyReserved(vk))) return false;
    unsigned char& place = k.vk[static_cast<std::size_t>(dir)][static_cast<std::size_t>(slot)];
    if (vk != 0)
        for (auto& row : k.vk)
            for (unsigned char& other : row)
                if (&other != &place && other == vk) other = place;
    place = static_cast<unsigned char>(vk);
    return true;
}

inline std::string keySettingName(int dir, int slot) {   // key_up, key_up2, key_down ...
    static const char* const names[kDirs] = {"up", "down", "left", "right"};
    return std::string("key_") + names[dir] + (slot == 1 ? "2" : "");
}

}  // namespace pacman::app
