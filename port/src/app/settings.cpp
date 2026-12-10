#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "settings.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace pacman::app {

const char* displayModeKey(DisplayMode m) noexcept {
    switch (m) {
    case DisplayMode::Borderless: return "borderless";
    case DisplayMode::Windowed: return "windowed";
    }
    return "borderless";
}

const char* displayModeLabel(DisplayMode m) noexcept {
    switch (m) {
    case DisplayMode::Borderless: return "BORDERLESS FULLSCREEN";
    case DisplayMode::Windowed: return "WINDOWED";
    }
    return "BORDERLESS FULLSCREEN";
}

namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

bool parseMode(const std::string& v, DisplayMode& out) {
    if (v == "fullscreen") {   // the exclusive full screen mode of an earlier version of the program no longer exists: its users get the borderless one
        out = DisplayMode::Borderless;
        return true;
    }
    for (DisplayMode m : {DisplayMode::Borderless, DisplayMode::Windowed})
        if (v == displayModeKey(m)) {
            out = m;
            return true;
        }
    return false;
}

bool parseInt(const std::string& v, int& out) {
    if (v.empty() || v.size() > 9) return false;
    std::size_t i = v[0] == '-' ? 1 : 0;
    if (i == v.size()) return false;
    for (std::size_t k = i; k < v.size(); ++k)
        if (v[k] < '0' || v[k] > '9') return false;
    out = std::atoi(v.c_str());
    return true;
}

bool parseBool(const std::string& v, bool& out) {
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

void makeDirectories(const std::wstring& file) {
    for (std::size_t i = 3; i < file.size(); ++i)   // from after "C:\"
        if (file[i] == L'\\' || file[i] == L'/') CreateDirectoryW(file.substr(0, i).c_str(), nullptr);   // an existing folder is fine
}

}  // namespace

std::wstring SettingsStore::defaultPath() {
    wchar_t env[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"PACMAN_SETTINGS", env, MAX_PATH * 2) > 0) return env;
    wchar_t base[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH * 2) == 0) return L"pacman_settings.ini";   // no profile folder: next to the program
    return std::wstring(base) + L"\\PacmanAppleIIPort\\settings.ini";
}

std::string SettingsStore::format(const Settings& s) {
    std::ostringstream o;
    o << "# Pac-Man (Apple II port) settings. Written by the program; you may edit it while the program is closed.\n";
    o << "version=1\n";
    o << "display_mode=" << displayModeKey(s.displayMode) << "\n";
    o << "background=" << backgroundKey(s.background) << "\n";
    o << "colour_mode=" << colourModeKey(s.colourMode) << "\n";
    o << "vibration=" << vibrationKey(s.vibration) << "\n";
    o << "lightbar=" << lightbarKey(s.lightbar) << "\n";
    o << "pause_on_focus_loss=" << (s.pauseWhenLeft ? "on" : "off") << "\n";
    o << "frame_counter=" << (s.frameCounter ? "on" : "off") << "\n";
    o << "scaling=" << (s.fill ? "fill" : "sharp") << "\n";
    o << "volume=" << s.volume * 10 << "\n";
    o << "mute=" << (s.mute ? "on" : "off") << "\n";
    o << "sound_filter=" << (s.soundFilter == 0 ? "off" : s.soundFilter == 1 ? "soft" : "warm") << "\n";
    for (int i = 0; i < kCrtOptionCount; ++i) o << crtOptionKey(static_cast<CrtOption>(i)) << "=" << crtGet(s.crt, static_cast<CrtOption>(i)) << "\n";
    if (!(s.keys == KeyBindings{}))   // only once the player has changed a key
        for (int d = 0; d < kDirs; ++d)
            for (int slot = 0; slot < 2; ++slot) {
                const unsigned vk = s.keys.vk[static_cast<std::size_t>(d)][static_cast<std::size_t>(slot)];
                o << keySettingName(d, slot) << "=" << (vk == 0 ? std::string("none") : keyName(vk)) << "\n";
            }
    if (s.desktopScale != 0 || s.desktopX != 0.0f || s.desktopY != 0.0f) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "desktop_x=%.2f\ndesktop_y=%.2f\n", static_cast<double>(s.desktopX), static_cast<double>(s.desktopY));
        o << "desktop_scale=" << s.desktopScale << "\n" << buf;
    }
    if (s.hasWindowRect) {
        o << "window_x=" << s.windowX << "\n";
        o << "window_y=" << s.windowY << "\n";
        o << "window_w=" << s.windowW << "\n";
        o << "window_h=" << s.windowH << "\n";
    }
    return o.str();
}

Settings SettingsStore::parse(const std::string& text) {
    Settings s;
    int x = 0, y = 0, w = 0, h = 0;
    bool haveX = false, haveY = false, haveW = false, haveH = false;
    std::string keyWords[kDirs][2];
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::string value = trim(line.substr(eq + 1));
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });   // BORDERLESS = borderless
        DisplayMode m;
        if (key == "display_mode") {
            if (parseMode(value, m)) s.displayMode = m;
        } else if (key == "colour_mode") {
            ColourMode cm;
            if (parseColourMode(value, cm)) s.colourMode = cm;
        } else if (key == "vibration") {
            VibrationLevel vl;
            if (parseVibration(value, vl)) s.vibration = vl;
        } else if (key == "pause_on_focus_loss") {
            if (value == "on" || value == "off") s.pauseWhenLeft = value == "on";
        } else if (key == "frame_counter") {
            if (value == "on" || value == "off") s.frameCounter = value == "on";
        } else if (key == "volume") {   // 0 to 100 in steps of 10; anything else keeps the default
            for (int v = 0; v <= 10; ++v)
                if (value == std::to_string(v * 10)) s.volume = v;
        } else if (key == "scaling") {
            if (value == "sharp" || value == "fill") s.fill = value == "fill";
        } else if (key == "mute") {
            if (value == "on" || value == "off") s.mute = value == "on";
        } else if (key == "sound_filter") {
            if (value == "off" || value == "soft" || value == "warm") s.soundFilter = value == "off" ? 0 : value == "soft" ? 1 : 2;
        } else if (key == "lightbar") {
            LightbarLevel ll;
            if (parseLightbar(value, ll)) s.lightbar = ll;
        } else if (key == "background") {
            Background bg;
            if (parseBackground(value, bg)) s.background = bg;
        } else if (key.rfind("key_", 0) == 0) {
            for (int d = 0; d < kDirs; ++d)
                for (int slot = 0; slot < 2; ++slot)
                    if (key == keySettingName(d, slot)) keyWords[d][slot] = value;
        } else if (key == "fps") {   // (removed setting: an old file may still have it; it is ignored)
        } else if (key.rfind("crt_", 0) == 0) {
            int n;
            for (int i = 0; i < kCrtOptionCount; ++i) {
                const CrtOption opt = static_cast<CrtOption>(i);
                if (key == crtOptionKey(opt) && parseInt(value, n) && n >= 0 && n < crtLevelCount(opt)) crtSet(s.crt, opt, n);
            }
        } else if (key == "desktop_scale") {
            int n;
            if (parseInt(value, n) && n >= 0 && n <= 64) s.desktopScale = n;
        } else if (key == "desktop_x" || key == "desktop_y") {
            char* end = nullptr;
            const double d = std::strtod(value.c_str(), &end);
            if (end != value.c_str() && *end == 0 && d > -2000.0 && d < 2000.0) (key == "desktop_x" ? s.desktopX : s.desktopY) = static_cast<float>(d);
        } else if (key == "window_x") {
            haveX = parseInt(value, x);
        } else if (key == "window_y") {
            haveY = parseInt(value, y);
        } else if (key == "window_w") {
            haveW = parseInt(value, w);
        } else if (key == "window_h") {
            haveH = parseInt(value, h);
        }   // anything else (an older or newer version's key): ignored
    }
    {   // the keys: anything unreadable, reserved or given twice leaves the usual keys
        KeyBindings keys;
        bool any = false, good = true;
        for (int d = 0; d < kDirs && good; ++d)
            for (int slot = 0; slot < 2 && good; ++slot) {
                const std::string& word = keyWords[d][slot];
                if (word.empty()) continue;
                any = true;
                const unsigned vk = word == "none" ? 0 : keyFromName(word);
                if (word != "none" && (vk == 0 || keyReserved(vk))) good = false;
                else keys.vk[static_cast<std::size_t>(d)][static_cast<std::size_t>(slot)] = static_cast<unsigned char>(vk);
            }
        // (a written file has all eight places; a place the file lacks is empty, not the arrow: the file is the whole table)
        if (any && good) {
            for (int d = 0; d < kDirs; ++d)
                for (int slot = 0; slot < 2; ++slot)
                    if (keyWords[d][slot].empty()) keys.vk[static_cast<std::size_t>(d)][static_cast<std::size_t>(slot)] = 0;
            std::array<unsigned char, 256> seen{};
            for (const auto& row : keys.vk)
                for (unsigned char v : row)
                    if (v != 0 && seen[v]++ != 0) good = false;
            if (good) s.keys = keys;
        }
    }
    if (haveX && haveY && haveW && haveH && w >= 1 && h >= 1 && w <= 20000 && h <= 20000) {
        s.hasWindowRect = true;
        s.windowX = std::clamp(x, -30000, 30000);
        s.windowY = std::clamp(y, -30000, 30000);
        s.windowW = w;
        s.windowH = h;
    }
    return s;
}

Settings SettingsStore::load(bool* fileExisted) const {
    std::ifstream f(std::filesystem::path(path_), std::ios::binary);
    if (fileExisted) *fileExisted = f.good();
    if (!f) return Settings{};
    std::ostringstream all;
    all << f.rdbuf();
    return parse(all.str());
}

bool SettingsStore::save(const Settings& s) const {
    const std::wstring tmp = path_ + L".tmp";
    makeDirectories(path_);
    {
        std::ofstream f(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!f) return false;
        const std::string text = format(s);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        f.flush();
        if (!f) {
            f.close();
            DeleteFileW(tmp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());   // the old file stays as it was
        return false;
    }
    return true;
}

}  // namespace pacman::app
