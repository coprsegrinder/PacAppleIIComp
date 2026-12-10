// TASK-034-4 (modernization): the program's settings and the file they are kept in. Plain text, one `key=value` per line (comments start with #); unknown keys are ignored and bad
// values fall back to the defaults, so an old, newer or damaged file can never stop the program from starting. Written to a temporary file and renamed over the old one, so a crash or a
// full disk can never leave a half-written settings file. Later sections add their keys here (resolution, background, colour mode, CRT filter, HDR, FPS, VSync).
#pragma once

#include <string>
#include <utility>

#include "background.h"
#include "colourmode.h"
#include "lightbar.h"
#include "vibration.h"
#include "crtfilter.h"
#include "fpsmode.h"
#include "keybind.h"

namespace pacman::app {

enum class DisplayMode { Borderless, Windowed };   // Borderless Fullscreen (the default) and Windowed; the exclusive "Fullscreen" of the first design was removed on the user's decision (2026-11-04)

const char* displayModeKey(DisplayMode m) noexcept;     // "borderless" / "windowed" (the file's words; an older file's "fullscreen" is read as borderless)
const char* displayModeLabel(DisplayMode m) noexcept;   // "BORDERLESS FULLSCREEN" / "WINDOWED" (the menu's words)

struct Settings {
    DisplayMode displayMode = DisplayMode::Borderless;      // the default: borderless fullscreen at the desktop's own resolution
    Background background = Background::Black;              // what is drawn around the picture
    ColourMode colourMode = ColourMode::Original;           // the picture as the colour TV showed it, or as a monochrome Apple II monitor showed it
    VibrationLevel vibration = VibrationLevel::Heavy;      // controller vibration (Off / Light / Heavy)
    LightbarLevel lightbar = LightbarLevel::On;         // the light bar of the DualShock 4 / DualSense (Off / On)
    FpsMode fps = FpsMode::Native;                          // how often the window shows the game's pictures (the game itself never depends on it)
    bool frameCounter = false;                              // P11: a readout of the pictures shown each second, top left
    bool pauseWhenLeft = true;                              // another program coming to the front opens the pause menu
    int volume = 10;                                        // tenths of the full level (10 = the sound as the speaker model makes it)
    bool mute = false;                                      // sound off (F9 or the Sound page)
    bool fill = false;                                      // Scaling: Fill; false = Sharp, whole-number sizes (P3)
    int soundFilter = 2;                                    // OUTPUT FILTER: 0 off, 1 soft, 2 warm (soundfilter.h)
    CrtFilter crt;                                          // the CRT filter options (all off = the picture exactly as the program makes it)
    KeyBindings keys;                                       // the keys that move Pac-Man (keybind.h); Restore Defaults leaves them
    int desktopScale = 0;                                   // the Apple II desktop's window: its picture scale (0 = the largest that fits) and its place (game pixels from the centred place)
    float desktopX = 0.0f, desktopY = 0.0f;
    bool hasWindowRect = false;                             // the picture area of the window as the user left it (screen position and size in pixels)
    int windowX = 0, windowY = 0, windowW = 0, windowH = 0;

    bool operator==(const Settings&) const = default;
};

class SettingsStore {
public:
    explicit SettingsStore(std::wstring path) : path_(std::move(path)) {}
    static std::wstring defaultPath();                       // %LOCALAPPDATA%\PacmanAppleIIPort\settings.ini (the environment variable PACMAN_SETTINGS names another file)
    const std::wstring& path() const noexcept { return path_; }
    Settings load(bool* fileExisted = nullptr) const;        // never fails: missing, empty, damaged or unreadable file = the defaults
    bool save(const Settings& s) const;                      // false if it could not be written; the old file is then still there, unchanged
    static std::string format(const Settings& s);            // the file's text
    static Settings parse(const std::string& text);          // the inverse; tolerant

private:
    std::wstring path_;
};

}  // namespace pacman::app
