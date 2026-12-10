// Tests of the game window (src/app/gamewindow): size and scale, full screen, hotkeys, key codes, page copy and repaint, a second thread feeding pages.
// They open real (mostly hidden) windows on the test machine's desktop and drive them with scripted messages; nothing is read from the keyboard.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <thread>
#include <vector>

#include "../src/app/gamewindow.h"
#include "../src/hires/hires.h"
#include "test_framework.h"

using namespace pacman;
using app::GameWindow;
using app::GameWindowOptions;

namespace {

// The real mouse pointer is parked in the top left corner while a test runs and put back afterwards: in full screen a pointer resting in the middle of the picture would sit on the menu panel
// and select an entry by hovering before the test presses a key.
struct CursorParked {
    POINT old{};
    bool ok = false;
    CursorParked() {
        ok = GetCursorPos(&old) != 0;
        SetCursorPos(0, 0);
    }
    ~CursorParked() {
        if (ok) SetCursorPos(old.x, old.y);
    }
};

void pump(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    MSG m;
    while (std::chrono::steady_clock::now() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(2);
    }
}

SIZE clientSize(HWND h) {
    RECT r{};
    GetClientRect(h, &r);
    return {r.right - r.left, r.bottom - r.top};
}

// Rows 0..3, the first two bytes (14 adjacent lit pixels): white on screen. The rest is black.
hires::Page whiteBlock() {
    hires::Page p;
    p.clear(0);
    for (int y = 0; y < 4; ++y)
        for (int c = 0; c < 2; ++c) p.set(hires::rowOffset(y) + static_cast<std::size_t>(c), 0x7F);
    return p;
}

// The window's client area through PrintWindow (this window only), as 0xRRGGBB values.
std::vector<unsigned> grab(HWND hwnd, int& w, int& h) {
    const SIZE cs = clientSize(hwnd);
    w = cs.cx;
    h = cs.cy;
    HDC wdc = GetDC(hwnd);
    HDC mem = CreateCompatibleDC(wdc);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<unsigned> out;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (PrintWindow(hwnd, mem, PW_CLIENTONLY | PW_RENDERFULLCONTENT)) {
            const auto* p = static_cast<const unsigned*>(bits);
            out.assign(p, p + static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
            for (auto& v : out) v &= 0xFFFFFF;
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(hwnd, wdc);
    return out;
}

}  // namespace

TEST(gamewindow_size_and_scale) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(w.scale() == 3);
    CHECK(clientSize(w.hwnd()).cx == 840 && clientSize(w.hwnd()).cy == 576);
    CHECK(w.setScale(5));
    CHECK(clientSize(w.hwnd()).cx == 1400 && clientSize(w.hwnd()).cy == 960);
    CHECK(!w.setScale(0));
    CHECK(!w.setScale(9));
    CHECK(w.scale() == 5);
    GameWindow clamped(GameWindowOptions{99, false});
    CHECK(clamped.scale() == 8);
}

TEST(gamewindow_hotkeys_change_scale_and_mute_and_are_not_game_keys) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(w.handleHotkey(VK_OEM_PLUS, true, false));
    CHECK(w.scale() == 4);
    CHECK(w.handleHotkey(VK_OEM_MINUS, true, false));
    CHECK(w.handleHotkey(VK_SUBTRACT, true, false));
    CHECK(w.scale() == 2);
    CHECK(!w.handleHotkey(VK_OEM_PLUS, false, false));  // without Ctrl it is not ours
    CHECK(w.scale() == 2);
    for (int i = 0; i < 10; ++i) w.handleHotkey(VK_ADD, true, false);
    CHECK(w.scale() == 8);  // stops at the limit
    CHECK(!w.muted());
    CHECK(w.handleHotkey(VK_F9, false, false));
    CHECK(w.muted());
    CHECK(w.handleHotkey(VK_F9, false, false));
    CHECK(!w.muted());
    // keys the GAME uses must never be taken as hotkeys (Esc is the game's pause)
    for (unsigned vk : {unsigned(VK_ESCAPE), unsigned('A'), unsigned('Z'), unsigned(VK_LEFT), unsigned(VK_RIGHT), unsigned(VK_SPACE), unsigned(VK_RETURN),
                        unsigned('S'), unsigned('1'), unsigned('2')})
        CHECK(!w.handleHotkey(vk, false, false));
    CHECK(!w.handleHotkey('S', true, false));        // Ctrl-S is the game's own sound switch
    CHECK(!w.handleHotkey(VK_F4, false, true));      // Alt+F4 is left to Windows
}

TEST(gamewindow_fullscreen_toggle_and_restore) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(w.handleHotkey(VK_F11, false, false));
    CHECK(w.fullscreen());
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(w.hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
    RECT r{};
    GetWindowRect(w.hwnd(), &r);
    CHECK(r.left == mi.rcMonitor.left && r.top == mi.rcMonitor.top && r.right == mi.rcMonitor.right && r.bottom == mi.rcMonitor.bottom);
    const SIZE cs = clientSize(w.hwnd());
    CHECK(w.effectiveScale() == std::max(1, std::min(static_cast<int>(cs.cx) / 280, static_cast<int>(cs.cy) / 192)));
    CHECK(w.setScale(2));  // remembered, not applied to the full-screen size
    CHECK(clientSize(w.hwnd()).cx == cs.cx);
    CHECK(w.handleHotkey(VK_RETURN, false, true));  // Alt+Enter leaves full screen
    CHECK(!w.fullscreen());
    CHECK(clientSize(w.hwnd()).cx == 560 && clientSize(w.hwnd()).cy == 384);  // scale 2 now
}

TEST(gamewindow_key_codes) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(!w.popKey().has_value());
    SendMessageW(w.hwnd(), WM_CHAR, 'a', 0);  // lower case becomes capital A = $C1
    SendMessageW(w.hwnd(), WM_CHAR, 'Z', 0);  // $DA
    SendMessageW(w.hwnd(), WM_CHAR, 0x13, 0);  // Ctrl-S = $93
    SendMessageW(w.hwnd(), WM_CHAR, 0x1B, 0);  // Esc is the pause menu key now (TASK-034-3): it is not an Apple II key any more
    SendMessageW(w.hwnd(), WM_CHAR, ' ', 0);   // $A0
    SendMessageW(w.hwnd(), WM_CHAR, '1', 0);   // $B1
    SendMessageW(w.hwnd(), WM_CHAR, 0x0D, 0);  // Return = $8D
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_LEFT, 0);   // $88
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_RIGHT, 0);  // $95
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_UP, 0);     // $C1
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_DOWN, 0);   // $DA
    SendMessageW(w.hwnd(), WM_CHAR, 0xE9, 0);         // not 7-bit: ignored
    const unsigned expect[] = {0xC1, 0xDA, 0x93, 0xA0, 0xB1, 0x8D, 0x88, 0x95, 0xC1, 0xDA};
    for (unsigned e : expect) {
        const auto k = w.popKey();
        CHECK(k.has_value());
        if (k) CHECK(*k == e);
    }
    CHECK(!w.popKey().has_value());
    for (int i = 0; i < 200; ++i) SendMessageW(w.hwnd(), WM_CHAR, 'a', 0);  // the queue is bounded
    int n = 0;
    while (w.popKey()) ++n;
    CHECK(n == 64);
}

TEST(gamewindow_shows_the_page_and_repaints_when_it_changes) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    w.setPage(whiteBlock());
    pump(250);  // the refresh timer notices the new page and repaints
    int cw = 0, ch = 0;
    auto px = grab(w.hwnd(), cw, ch);
    CHECK(px.size() == static_cast<std::size_t>(840 * 576));
    if (px.size() != static_cast<std::size_t>(840 * 576)) return;
    CHECK(px[(0 * 3 + 1) * 840 + 1 * 3 + 1] == 0xFFFFFF);  // inside the lit block (apple pixel 1,0)
    CHECK(px[(10 * 3) * 840 + 100 * 3] == 0x000000);       // far away: black
    hires::Page other;
    other.clear(0);
    w.setPage(other);
    pump(250);
    px = grab(w.hwnd(), cw, ch);
    CHECK(px.size() == static_cast<std::size_t>(840 * 576));
    if (px.size() == static_cast<std::size_t>(840 * 576)) CHECK(px[1 * 840 + 1] == 0x000000);  // the old block is gone
}

TEST(gamewindow_accepts_pages_from_another_thread) {
    GameWindow w(GameWindowOptions{2, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    std::atomic<bool> done{false};
    std::thread feeder([&] {
        for (int i = 0; i < 300; ++i) {
            if (i % 2 == 0) {
                w.setPage(whiteBlock());
            } else {
                hires::Page p;
                p.clear(0);
                w.setPage(p);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        w.setPage(whiteBlock());  // the last page wins
        done = true;
    });
    while (!done) pump(10);
    feeder.join();
    pump(250);
    int cw = 0, ch = 0;
    const auto px = grab(w.hwnd(), cw, ch);
    CHECK(px.size() == static_cast<std::size_t>(560 * 384));
    if (px.size() == static_cast<std::size_t>(560 * 384)) CHECK(px[(0 * 2 + 1) * 560 + 1 * 2 + 1] == 0xFFFFFF);
}

// ---- TASK-034-0/1: the picture through Direct3D 11, and where it sits ----
#include <cstdlib>

#include "../src/app/display_layout.h"
#include "../src/video/colour.h"

namespace {

// A page with every byte different in a repeatable way: all colours, palette bits and neighbouring pixels occur.
hires::Page busyPage() {
    hires::Page p;
    std::uint32_t s = 12345;
    for (std::size_t i = 0; i < hires::kPageBytes; ++i) {
        s = s * 1664525u + 1013904223u;
        p.set(i, static_cast<std::uint8_t>(s >> 24));
    }
    return p;
}

// What the window must show: the picture scaled by a whole number (nearest neighbour), centred, black around it.
std::vector<unsigned> expected(const hires::Page& page, int cw, int ch) {
    std::array<std::uint32_t, 280 * 192> px{};
    video::renderArgb(page, px);
    std::vector<unsigned> out(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch), 0u);
    const app::Viewport vp = app::computeViewport(cw, ch);
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) out[static_cast<std::size_t>(vp.y + y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(vp.x + x)] = px[static_cast<std::size_t>(y / vp.scale) * 280 + static_cast<std::size_t>(x / vp.scale)] & 0xFFFFFF;
    return out;
}

std::size_t differences(const std::vector<std::uint32_t>& got, const std::vector<unsigned>& want) {
    if (got.size() != want.size()) return got.size() + want.size() + 1;
    std::size_t bad = 0;
    for (std::size_t i = 0; i < got.size(); ++i) bad += (got[i] & 0xFFFFFF) != want[i];
    return bad;
}

}  // namespace

TEST(display_layout_whole_number_scale_centred_bars_on_every_aspect_ratio) {
    struct Case { int cw, ch, scale, x, y; const char* name; };
    const Case cases[] = {
        {840, 576, 3, 0, 0, "exact 3x"},
        {1920, 1080, 5, 260, 60, "16:9 1080p"},
        {2560, 1080, 5, 580, 60, "21:9 2560x1080"},
        {3440, 1440, 7, 740, 48, "21:9 3440x1440"},
        {5120, 1440, 7, 1580, 48, "32:9"},
        {3840, 2160, 11, 380, 24, "16:9 4K"},
        {1920, 1200, 6, 120, 24, "16:10"},
        {1024, 768, 3, 92, 96, "4:3 1024x768"},
        {1280, 960, 4, 80, 96, "4:3 1280x960"},
        {1280, 720, 3, 220, 72, "16:9 720p"},
        {280, 192, 1, 0, 0, "exactly 1x"},
    };
    for (const Case& c : cases) {
        const app::Viewport v = app::computeViewport(c.cw, c.ch);
        const bool ok = v.scale == c.scale && v.w == 280 * c.scale && v.h == 192 * c.scale && v.x == c.x && v.y == c.y;
        if (!ok) std::printf("    %s: scale %d at %d,%d size %dx%d\n", c.name, v.scale, v.x, v.y, v.w, v.h);
        CHECK(ok);
        CHECK(v.x >= 0 && v.y >= 0 && v.x + v.w <= c.cw && v.y + v.h <= c.ch);                  // inside the screen
        CHECK(std::abs(v.x - (c.cw - v.x - v.w)) <= 1 && std::abs(v.y - (c.ch - v.y - v.h)) <= 1);   // centred
    }
    // smaller than 1x: shrunk by the largest fraction that fits, still 280:192, never larger than the area
    for (const auto& s : {std::pair<int, int>{200, 100}, std::pair<int, int>{100, 300}, std::pair<int, int>{279, 191}, std::pair<int, int>{50, 50}}) {
        const app::Viewport v = app::computeViewport(s.first, s.second);
        CHECK(v.scale == 0 && !v.empty() && v.w <= s.first && v.h <= s.second);
        CHECK(std::abs(static_cast<double>(v.w) / v.h - 280.0 / 192.0) < 0.05);
    }
    CHECK(app::computeViewport(0, 100).empty() && app::computeViewport(100, -5).empty());
}

TEST(direct3d_picture_equals_the_cpu_scaled_picture_byte_for_byte) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK_MSG(w.usesDirect3d(), "Direct3D 11 (hardware or WARP) could not start on this machine");
    if (!w.usesDirect3d()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    CHECK(w.captureFrame(got, cw, ch));
    CHECK(cw == 840 && ch == 576);
    std::size_t bad = differences(got, expected(page, cw, ch));
    std::printf("    3x window 840 x 576: %zu of %zu pixels differ\n", bad, got.size());
    CHECK(bad == 0);
    // a client area of another shape: bars on every side
    const SIZE sizes[] = {{1000, 700}, {1920, 1080}, {2560, 1080}, {1024, 768}, {1280, 720}};
    for (const SIZE& s : sizes) {
        RECT r{0, 0, s.cx, s.cy};
        AdjustWindowRect(&r, static_cast<DWORD>(GetWindowLongW(w.hwnd(), GWL_STYLE)), FALSE);
        SetWindowPos(w.hwnd(), nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        pump(30);
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(cw == s.cx && ch == s.cy);
        bad = differences(got, expected(page, cw, ch));
        std::printf("    client %ld x %ld: scale %d, %zu pixels differ\n", s.cx, s.cy, app::computeViewport(cw, ch).scale, bad);
        CHECK(bad == 0);
    }
}

TEST(direct3d_full_screen_toggle_keeps_the_picture_and_the_game_untouched) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    for (int round = 0; round < 3; ++round) {
        CHECK(w.handleHotkey(VK_RETURN, false, true));   // Alt+Enter: full screen
        pump(30);
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(w.hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
        CHECK(cw == mi.rcMonitor.right - mi.rcMonitor.left && ch == mi.rcMonitor.bottom - mi.rcMonitor.top);
        const std::size_t bad = differences(got, expected(page, cw, ch));
        std::printf("    round %d full screen %d x %d: %zu pixels differ\n", round, cw, ch, bad);
        CHECK(bad == 0);
        CHECK(w.handleHotkey(VK_RETURN, false, true));   // and back
        pump(30);
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(cw == 840 && ch == 576 && differences(got, expected(page, cw, ch)) == 0);
    }
}

TEST(gdi_fallback_still_draws_when_direct3d_is_switched_off) {
    _putenv_s("PACMAN_GDI", "1");
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (w.ok()) {
            CHECK(!w.usesDirect3d());
            w.setPage(whiteBlock());
            pump(250);
            int cw = 0, ch = 0;
            const auto px = grab(w.hwnd(), cw, ch);
            CHECK(px.size() == static_cast<std::size_t>(840 * 576));
            if (px.size() == static_cast<std::size_t>(840 * 576)) CHECK(px[(0 * 3 + 1) * 840 + 1 * 3 + 1] == 0xFFFFFF && px[(10 * 3) * 840 + 100 * 3] == 0x000000);
        }
    }
    _putenv_s("PACMAN_GDI", "");
}

// A VISIBLE window must stay visible, cover its monitor, and show the picture in full screen and back (the hidden-window test above cannot see this: it found no bug where users saw
// a black screen with a white block, 2026-11-04).
TEST(visible_window_full_screen_stays_visible_and_shows_the_picture) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    pump(100);
    CHECK(IsWindowVisible(w.hwnd()) != FALSE);
    w.handleHotkey(VK_F11, false, false);
    pump(200);
    CHECK(w.fullscreen());
    CHECK_MSG(IsWindowVisible(w.hwnd()) != FALSE, "the window is hidden after going full screen");
    CHECK((GetWindowLongW(w.hwnd(), GWL_STYLE) & WS_VISIBLE) != 0);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(w.hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
    RECT r{};
    GetWindowRect(w.hwnd(), &r);
    CHECK(r.left == mi.rcMonitor.left && r.top == mi.rcMonitor.top && r.right == mi.rcMonitor.right && r.bottom == mi.rcMonitor.bottom);
    if (w.usesDirect3d()) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(cw == mi.rcMonitor.right - mi.rcMonitor.left && ch == mi.rcMonitor.bottom - mi.rcMonitor.top);
        CHECK(differences(got, expected(page, cw, ch)) == 0);
    }
    w.handleHotkey(VK_F11, false, false);
    pump(200);
    CHECK(!w.fullscreen() && IsWindowVisible(w.hwnd()) != FALSE);
    CHECK(clientSize(w.hwnd()).cx == 840 && clientSize(w.hwnd()).cy == 576);
}

// ---- TASK-034-1: full screen must not touch the game or its clock ----
#include "../src/core/cycleclock.h"
#include "../src/core/gamedriver.h"
#include "flow_common.h"

TEST(full_screen_switching_while_the_game_runs_changes_nothing_in_the_game) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int toggles = 0; };
    const auto run = [&](bool toggle) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, false});
        CHECK(w.ok());
        std::atomic<bool> done{false};
        std::thread worker([&] {   // the game thread, as in the program: ticks, and the newest page goes to the window
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        while (!done) {
            if (toggle) {
                w.setFullscreen(!w.fullscreen());
                ++res.toggles;
            }
            pump(2);
        }
        worker.join();
        if (w.fullscreen()) w.setFullscreen(false);
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result toggled = run(true);
    std::printf("    %d ticks; %d full screen switches while it ran; page equal %d, score byte %u / %u\n", kTicks, toggled.toggles, plain.page == toggled.page, plain.score, toggled.score);
    CHECK(toggled.toggles >= 3);
    CHECK(plain.page == toggled.page);
    CHECK(plain.score == toggled.score && plain.level == toggled.level);
}

TEST(full_screen_switching_does_not_change_the_cycles_the_clock_hands_out) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {   // the game thread's pacing loop
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int toggles = 0;
    while (!done) {
        w.setFullscreen(!w.fullscreen());
        ++toggles;
        pump(20);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d switches in 0.8 s; cycles handed out %lld, exact for the elapsed time %lld, skipped %lld\n", toggles, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(toggles >= 10);
    CHECK(handed == exact);        // not one cycle lost or gained
    CHECK(clock.skipped() == 0);   // the pacing never fell behind
}

TEST(full_screen_holding_the_key_down_switches_once_and_a_display_change_refits_the_window) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const LPARAM first = 1, repeat = (1 << 30) | 1;
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_F11, first);
    CHECK(w.fullscreen());
    for (int i = 0; i < 5; ++i) SendMessageW(w.hwnd(), WM_KEYDOWN, VK_F11, repeat);   // auto-repeat of the held key
    CHECK(w.fullscreen());
    // the window is moved/resized by something else (a display change): it covers its monitor again
    SetWindowPos(w.hwnd(), nullptr, 10, 10, 400, 300, SWP_NOZORDER | SWP_NOACTIVATE);
    SendMessageW(w.hwnd(), WM_DISPLAYCHANGE, 32, 0);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(w.hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
    RECT r{};
    GetWindowRect(w.hwnd(), &r);
    CHECK(r.left == mi.rcMonitor.left && r.top == mi.rcMonitor.top && r.right == mi.rcMonitor.right && r.bottom == mi.rcMonitor.bottom);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_F11, first);
    CHECK(!w.fullscreen());
}

TEST(background_fill_reaches_the_bars_and_not_the_picture) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    CHECK(w.background() == app::Background::Black);
    CHECK(app::backgroundFill(app::Background::Black).r == 0.0f);
    const hires::Page page = busyPage();
    w.setPage(page);
    RECT r{0, 0, 1000, 700};
    AdjustWindowRect(&r, static_cast<DWORD>(GetWindowLongW(w.hwnd(), GWL_STYLE)), FALSE);
    SetWindowPos(w.hwnd(), nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(30);
    w.setBackground(app::Background::Black);
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    CHECK(w.captureFrame(got, cw, ch));
    const app::Viewport vp = app::computeViewport(cw, ch);
    std::size_t barsNotBlack = 0, bars = 0;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const bool inside = x >= vp.x && x < vp.x + vp.w && y >= vp.y && y < vp.y + vp.h;
            if (!inside) {
                ++bars;
                barsNotBlack += (got[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF) != 0;
            }
        }
    std::printf("    %zu bar pixels, %zu not black\n", bars, barsNotBlack);
    CHECK(bars > 0 && barsNotBlack == 0);
    CHECK(differences(got, expected(page, cw, ch)) == 0);
}

// ---- TASK-034-2: windowed mode: free resizing, the picture centred at a whole-number scale, optional removal of the title bar and frame ----
namespace {

// Gives the window this client area (the outer size follows the style and the DPI of the window).
void setClient(HWND h, int cw, int ch) {
    const DWORD style = static_cast<DWORD>(GetWindowLongW(h, GWL_STYLE));
    RECT r{0, 0, cw, ch};
    if ((style & WS_CAPTION) == WS_CAPTION) AdjustWindowRectExForDpi(&r, style, FALSE, 0, GetDpiForWindow(h));
    SetWindowPos(h, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

POINT clientOrigin(HWND h) {
    POINT p{0, 0};
    ClientToScreen(h, &p);
    return p;
}

// The part of the frame that is not black outside the viewport (must be nothing) and inside it (must be most of it).
void checkShape(const std::vector<std::uint32_t>& got, int cw, int ch, const app::Viewport& vp, std::size_t& outsideLit, std::size_t& insideLit, std::size_t& inside) {
    outsideLit = insideLit = inside = 0;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const bool in = x >= vp.x && x < vp.x + vp.w && y >= vp.y && y < vp.y + vp.h;
            const bool lit = (got[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF) != 0;
            if (in) {
                ++inside;
                insideLit += lit;
            } else {
                outsideLit += lit;
            }
        }
}

}  // namespace

TEST(windowed_free_resizing_keeps_the_picture_shape_centred_with_bars) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    // any size: whole-number scale where it fits (the picture is compared pixel for pixel), a fractional fit below 1x (shape and bars are checked)
    const SIZE sizes[] = {{840, 576}, {777, 555}, {1000, 700}, {1500, 400}, {400, 900}, {2000, 1200}, {281, 193}, {200, 140}, {150, 100}};
    for (const SIZE& s : sizes) {
        setClient(w.hwnd(), s.cx, s.cy);
        pump(20);
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(cw == s.cx && ch == s.cy);
        const app::Viewport vp = app::computeViewport(cw, ch);
        if (vp.scale >= 1) {
            const std::size_t bad = differences(got, expected(page, cw, ch));
            std::printf("    client %ld x %ld: scale %d at %d,%d, %zu pixels differ\n", s.cx, s.cy, vp.scale, vp.x, vp.y, bad);
            CHECK(bad == 0);
        } else {
            std::size_t outside = 0, lit = 0, inside = 0;
            checkShape(got, cw, ch, vp, outside, lit, inside);
            std::printf("    client %ld x %ld: fractional fit %d x %d at %d,%d, %zu lit outside, %zu of %zu lit inside\n", s.cx, s.cy, vp.w, vp.h, vp.x, vp.y, outside, lit, inside);
            CHECK(outside == 0 && lit > inside / 4);   // the test page is about half lit; nothing outside the viewport
            CHECK(std::abs(static_cast<double>(vp.w) / vp.h - 280.0 / 192.0) < 0.02);
        }
    }
    // the smallest the window can be is a half-size picture; a smaller request is raised to it
    setClient(w.hwnd(), 10, 10);
    const SIZE tiny = clientSize(w.hwnd());
    CHECK(tiny.cx >= 140 && tiny.cy >= 96);
}

TEST(windowed_leaving_full_screen_gives_back_the_window_as_it_was) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    setClient(w.hwnd(), 1000, 700);
    SetWindowPos(w.hwnd(), nullptr, 120, 90, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(20);
    const POINT o0 = clientOrigin(w.hwnd());
    const SIZE s0 = clientSize(w.hwnd());
    w.setFullscreen(true);
    pump(30);
    w.setFullscreen(false);
    pump(30);
    CHECK(clientSize(w.hwnd()).cx == s0.cx && clientSize(w.hwnd()).cy == s0.cy);   // 1000 x 700, not the preset size
    CHECK(clientOrigin(w.hwnd()).x == o0.x && clientOrigin(w.hwnd()).y == o0.y);
    CHECK(IsWindowVisible(w.hwnd()) != FALSE);
    // Ctrl+Plus / Ctrl+Minus step from the scale the picture has now (1000 x 700 is scale 3)
    CHECK(w.handleHotkey(VK_ADD, true, false));
    CHECK(clientSize(w.hwnd()).cx == 1120 && clientSize(w.hwnd()).cy == 768);
    setClient(w.hwnd(), 1000, 700);
    CHECK(w.handleHotkey(VK_SUBTRACT, true, false));
    CHECK(clientSize(w.hwnd()).cx == 560 && clientSize(w.hwnd()).cy == 384);
}

TEST(borderless_windowed_mode_removes_title_bar_and_frame_and_keeps_resizing) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1000, 700);
    pump(30);
    CHECK(w.borders());
    CHECK((GetWindowLongW(w.hwnd(), GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
    const POINT o0 = clientOrigin(w.hwnd());
    const SIZE s0 = clientSize(w.hwnd());
    for (int round = 0; round < 6; ++round) {   // off and on again: the picture area never moves or changes size
        CHECK(w.handleHotkey(VK_F8, false, false));
        pump(20);
        CHECK(!w.borders());
        const LONG style = GetWindowLongW(w.hwnd(), GWL_STYLE);
        CHECK((style & WS_CAPTION) != WS_CAPTION && (style & WS_THICKFRAME) != 0 && (style & WS_VISIBLE) != 0);   // no title bar; still resizable; still shown
        CHECK(IsWindowVisible(w.hwnd()) != FALSE);
        CHECK(clientSize(w.hwnd()).cx == s0.cx && clientSize(w.hwnd()).cy == s0.cy);
        CHECK(clientOrigin(w.hwnd()).x == o0.x && clientOrigin(w.hwnd()).y == o0.y);
        RECT wr{};
        GetWindowRect(w.hwnd(), &wr);
        CHECK(wr.left == o0.x && wr.top == o0.y && wr.right - wr.left == s0.cx && wr.bottom - wr.top == s0.cy);   // the whole window is the picture area
        if (w.usesDirect3d()) {
            std::vector<std::uint32_t> got;
            int cw = 0, ch = 0;
            CHECK(w.captureFrame(got, cw, ch));
            CHECK(cw == s0.cx && ch == s0.cy && differences(got, expected(page, cw, ch)) == 0);
        }
        CHECK(w.handleHotkey(VK_F8, false, false));
        pump(20);
        CHECK(w.borders() && (GetWindowLongW(w.hwnd(), GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
        CHECK(clientSize(w.hwnd()).cx == s0.cx && clientSize(w.hwnd()).cy == s0.cy);
        CHECK(clientOrigin(w.hwnd()).x == o0.x && clientOrigin(w.hwnd()).y == o0.y);
    }
    // without the frame: resize edges and the dragging area are found by the window itself
    w.setBorders(false);
    pump(20);
    RECT wr{};
    GetWindowRect(w.hwnd(), &wr);
    const auto hit = [&](int x, int y) { return static_cast<int>(SendMessageW(w.hwnd(), WM_NCHITTEST, 0, MAKELPARAM(static_cast<short>(x), static_cast<short>(y)))); };
    const int midX = (wr.left + wr.right) / 2, midY = (wr.top + wr.bottom) / 2;
    CHECK(hit(wr.left + 1, midY) == HTLEFT && hit(wr.right - 2, midY) == HTRIGHT);
    CHECK(hit(midX, wr.top + 1) == HTTOP && hit(midX, wr.bottom - 2) == HTBOTTOM);
    CHECK(hit(wr.left + 1, wr.top + 1) == HTTOPLEFT && hit(wr.right - 2, wr.top + 1) == HTTOPRIGHT);
    CHECK(hit(wr.left + 1, wr.bottom - 2) == HTBOTTOMLEFT && hit(wr.right - 2, wr.bottom - 2) == HTBOTTOMRIGHT);
    CHECK(hit(midX, midY) == HTCAPTION);   // dragging the picture moves the window
    // it can still be given any size (the same call the resize edges end in); the picture follows
    for (const SIZE& s : {SIZE{840, 576}, SIZE{1280, 720}, SIZE{700, 900}}) {
        setClient(w.hwnd(), s.cx, s.cy);
        pump(20);
        CHECK(clientSize(w.hwnd()).cx == s.cx && clientSize(w.hwnd()).cy == s.cy);
        if (w.usesDirect3d()) {
            std::vector<std::uint32_t> got;
            int cw = 0, ch = 0;
            CHECK(w.captureFrame(got, cw, ch));
            CHECK(cw == s.cx && ch == s.cy && differences(got, expected(page, cw, ch)) == 0);
        }
    }
    // full screen with the frame removed: back from it the window is still bare and the picture area is the same
    w.setFullscreen(true);
    pump(30);
    CHECK(w.setScale(2));   // asked for while in full screen: applies on the way back
    w.setBorders(true);   // changed while in full screen: applies on the way back
    w.setFullscreen(false);
    pump(30);
    CHECK(w.borders() && (GetWindowLongW(w.hwnd(), GWL_STYLE) & WS_CAPTION) == WS_CAPTION && IsWindowVisible(w.hwnd()) != FALSE);
    CHECK(clientSize(w.hwnd()).cx == 560 && clientSize(w.hwnd()).cy == 384);   // the scale asked for meanwhile
}

// The game thread must not notice any of it: window size changes and frame removal while 150,000 game ticks run leave the page, score and level exactly as without.
TEST(resizing_and_removing_the_frame_while_the_game_runs_changes_nothing_in_the_game) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int changes = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, false});
        CHECK(w.ok());
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        const SIZE sizes[] = {{840, 576}, {1000, 700}, {1280, 720}, {500, 900}, {2000, 800}, {300, 200}};
        while (!done) {
            if (disturb) {
                setClient(w.hwnd(), sizes[res.changes % 6].cx, sizes[res.changes % 6].cy);
                if (res.changes % 4 == 3) w.setBorders(!w.borders());
                ++res.changes;
            }
            pump(2);
        }
        worker.join();
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks; %d size/frame changes while it ran; page equal %d, score byte %u / %u\n", kTicks, disturbed.changes, plain.page == disturbed.page, plain.score, disturbed.score);
    CHECK(disturbed.changes >= 6);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
}

TEST(resizing_does_not_change_the_cycles_the_clock_hands_out) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int changes = 0;
    while (!done) {
        setClient(w.hwnd(), 400 + (changes * 97) % 1400, 300 + (changes * 61) % 700);
        if (changes % 5 == 4) w.setBorders(!w.borders());
        ++changes;
        pump(15);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d size/frame changes in 0.8 s; cycles handed out %lld, exact %lld, skipped %lld\n", changes, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(changes >= 10);
    CHECK(handed == exact && clock.skipped() == 0);
}

// ---- TASK-034-3: the pause menu ----
#include "../src/app/audio.h"
#include "../src/app/pausegate.h"
#include "../src/app/pausemenu.h"
#include "../src/core/textscreen.h"

namespace {

using app::PauseMenu;

const char* charRomPath() { return "Apple II roms/Apple II Character ROM - 341-0036.bin"; }

bool loadFont(core::CharacterRom& rom) {
    if (rom.load(charRomPath())) return true;
    std::printf("    (character ROM not found at %s)\n", charRomPath());
    return false;
}

// The centre of an item of the menu in picture coordinates.
// The centre of an entry of a page of the menu, in picture coordinates (the page is reached by keys).
POINT itemPointOn(PauseMenu::Page page, int index) {
    PauseMenu m;
    m.show();
    if (page == PauseMenu::Page::Graphics) {
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Select);
    } else if (page == PauseMenu::Page::Confirm) {
        for (int i = 0; i < 7; ++i) m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Select);
    }
    const PauseMenu::Point c = m.itemCenter(index);
    return POINT{c.x, c.y};
}
POINT mainItem(int i) { return itemPointOn(PauseMenu::Page::Main, i); }
POINT graphicsItem(int i) { return itemPointOn(PauseMenu::Page::Graphics, i + 1); }   // (entry i after the frame counter, the first row: the entries keep their old numbers)
POINT frameCounterItem() { return itemPointOn(PauseMenu::Page::Graphics, 0); }
POINT confirmItem(int i) { return itemPointOn(PauseMenu::Page::Confirm, i); }

// A client position (for a window message) of a picture pixel at the window's present scale.
LPARAM clientPos(HWND h, int px, int py) {
    RECT rc{};
    GetClientRect(h, &rc);
    const app::Viewport vp = app::computeViewport(static_cast<int>(rc.right), static_cast<int>(rc.bottom));
    return MAKELPARAM(static_cast<short>(vp.x + px * vp.w / 280), static_cast<short>(vp.y + py * vp.h / 192));
}

}  // namespace

TEST(pause_menu_keyboard_navigation_pages_and_actions) {
    PauseMenu m;
    CHECK(!m.open() && m.key(PauseMenu::Key::Down) == PauseMenu::Action::None);   // closed: keys do nothing
    m.show();
    CHECK(m.open() && m.page() == PauseMenu::Page::Main && m.selected() == 0 && m.itemCount() == 8);
    // the entries in order (Resume, New Game, Graphics Options, Sound, Controls, Achievements, Restore Defaults, Quit Game), selection wraps round
    for (int i = 1; i <= 7; ++i) {
        m.key(PauseMenu::Key::Down);
        CHECK(m.selected() == i);
    }
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 0);
    m.key(PauseMenu::Key::Up);
    CHECK(m.selected() == 7);
    // New Game asks first, on NO; NO and Esc go back to it; YES hides the menu and asks the program to start over
    m.show();
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::NewGameConfirm && m.selected() == 0 && m.itemCount() == 2);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 1 && m.open());   // NO
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 1);   // Esc
    m.key(PauseMenu::Key::Select);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NewGame && !m.open());   // YES
    m.show();
    // Resume closes it
    m.show();
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::Resume && !m.open());
    // Esc on the main page resumes
    m.show();
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::Resume && !m.open());
    // Graphics Settings: its page, the toggle, Back and Esc return to the main page on the entry that led there
    m.show();
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Graphics && m.selected() == 0 && m.itemCount() == 9);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::ToggleFrameCounter && m.key(PauseMenu::Key::Right) == PauseMenu::Action::ToggleFrameCounter && m.key(PauseMenu::Key::Left) == PauseMenu::Action::ToggleFrameCounter);   // Frame Counter: the first row
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextDisplayMode && m.page() == PauseMenu::Page::Graphics);   // Display Mode: Enter = next
    CHECK(m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextDisplayMode && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousDisplayMode);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 2 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextResolution && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextResolution && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousResolution);   // Resolution
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 3 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::ToggleBorders && m.key(PauseMenu::Key::Left) == PauseMenu::Action::ToggleBorders);   // Window Borders
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 4 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextBackground && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextBackground && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousBackground);   // Background
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 5 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextColourMode && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextColourMode && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousColourMode);   // Colour Mode
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 6 && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousCrtPreset && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextCrtPreset);   // CRT Filter: left/right = the preset
    // Enter opens the CRT page: Preset, the nine options (left/right/Enter change one degree) and Back; Esc returns to the graphics page on the CRT entry
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Crt && m.selected() == 0 && m.itemCount() == 11);
    CHECK(m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextCrtPreset && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousCrtPreset && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextCrtPreset);
    for (int i = 0; i < app::kCrtOptionCount; ++i) {
        m.key(PauseMenu::Key::Down);
        CHECK(m.selected() == i + 1);
        CHECK(m.key(PauseMenu::Key::Right) == PauseMenu::Action::CrtOptionStep && m.crtOption() == static_cast<app::CrtOption>(i) && m.crtDir() == 1);
        CHECK(m.key(PauseMenu::Key::Left) == PauseMenu::Action::CrtOptionStep && m.crtOption() == static_cast<app::CrtOption>(i) && m.crtDir() == -1);
        CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::CrtOptionStep && m.crtDir() == 1);
    }
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 10 && m.key(PauseMenu::Key::Left) == PauseMenu::Action::None);   // Back
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Graphics && m.selected() == 6);
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Graphics && m.selected() == 6);   // Esc from the CRT page
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 7 && m.key(PauseMenu::Key::Left) == PauseMenu::Action::TogglePauseWhenLeft && m.key(PauseMenu::Key::Select) == PauseMenu::Action::TogglePauseWhenLeft);   // Pause When Left
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 8 && m.key(PauseMenu::Key::Left) == PauseMenu::Action::None);   // Back: left/right do nothing (there is no FPS entry any more)
    m.key(PauseMenu::Key::Select);   // Back
    CHECK(m.page() == PauseMenu::Page::Main && m.selected() == 2);
    m.key(PauseMenu::Key::Select);
    CHECK(m.page() == PauseMenu::Page::Graphics);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 2 && m.open());
    // Sound: volume (left / right / Enter), mute, Back; Esc returns to the entry
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 3 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Sound && m.itemCount() == 3);
    CHECK(m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousVolume && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextVolume && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextVolume);
    m.key(PauseMenu::Key::Down);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::ToggleMute);
    m.key(PauseMenu::Key::Down);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 3);
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 3);
    // Controls: the page opens on the device in use; Left / Right browse the three devices; Back returns to the entry
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 4);
    m.setInUseDevice(2);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Controls && m.itemCount() == 5 && m.controlsDevice() == 2);
    m.key(PauseMenu::Key::Right);
    CHECK(m.controlsDevice() == 0);
    m.key(PauseMenu::Key::Left);
    CHECK(m.controlsDevice() == 2);
    m.setInUseDevice(1);   // the player picks up another device: the page stays on what the Device row shows
    CHECK(m.controlsDevice() == 2 && m.inUseDevice() == 1);
    m.key(PauseMenu::Key::Left);
    CHECK(m.controlsDevice() == 1);
    m.key(PauseMenu::Key::Select);   // Enter on the device entry also goes on to the next one
    CHECK(m.controlsDevice() == 2);
    // the Vibration entry: Left / Right / Enter change it (a pad is shown here, so Down skips the greyed Change Bindings)
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 2 && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextVibration && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousVibration && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextVibration);
    CHECK(m.controlsDevice() == 2);   // (the device is not touched)
    // the Light Bar entry: Left / Right / Enter change it
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 3 && m.key(PauseMenu::Key::Right) == PauseMenu::Action::NextLightbar && m.key(PauseMenu::Key::Left) == PauseMenu::Action::PreviousLightbar && m.key(PauseMenu::Key::Select) == PauseMenu::Action::NextLightbar);
    CHECK(m.controlsDevice() == 2);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 4);
    m.key(PauseMenu::Key::Select);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    CHECK(m.controlsDevice() != 0 && m.selected() == 4);   // a pad is shown: Down skipped the greyed Change Bindings (2, 3, 4)
    m.key(PauseMenu::Key::Up); m.key(PauseMenu::Key::Up); m.key(PauseMenu::Key::Up);   // 3, 2, then past the greyed row to the device
    CHECK(m.selected() == 0);
    for (int i = 0; i < 3 && m.controlsDevice() != 0; ++i) m.key(PauseMenu::Key::Left);   // back to the keyboard
    CHECK(m.controlsDevice() == 0);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Keys && m.itemCount() == 6 && m.selected() == 0);   // Change Bindings opens its page
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Controls && m.selected() == 1);   // Back from it: on Change Bindings
    m.key(PauseMenu::Key::Down); m.key(PauseMenu::Key::Down); m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 4 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 4);   // Back entry
    // Achievements: a list of 22 followed by Credits, Reset Progress and Back; it scrolls with the selection
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 5);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Achievements && m.itemCount() == 25 && m.selected() == 0 && m.scrollTop() == 0);
    for (int i = 0; i < 7; ++i) m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 7 && m.scrollTop() == 0);        // the eighth row is the last one visible
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 8 && m.scrollTop() == 1);        // the list scrolls
    m.key(PauseMenu::Key::Up);
    CHECK(m.selected() == 7 && m.scrollTop() == 1);        // (and does not jump back)
    for (int i = 0; i < 9; ++i) m.key(PauseMenu::Key::Up);
    CHECK(m.selected() == 23 && m.scrollTop() == 17);      // up from the top wraps to the end: Back is 24, this is Reset Progress
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::ResetConfirm && m.selected() == 0);   // the safe answer first (NO)
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Achievements && m.selected() == 23);   // cancel
    m.key(PauseMenu::Key::Select);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::ResetAchievements && m.page() == PauseMenu::Page::Achievements);   // confirm
    m.key(PauseMenu::Key::Up);
    CHECK(m.selected() == 22 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Credits);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Achievements && m.selected() == 22);
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Achievements && m.selected() == 22);   // Enter on its Back entry
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 24 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 5);
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 5);
    // Restore Defaults asks first, like Quit Game: Cancel is selected, so Enter twice does not restore; Esc cancels; Confirm restores
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 6);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::RestoreConfirm && m.selected() == 0);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 6);   // Cancel: back to the menu
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 6);   // Esc = cancel
    m.key(PauseMenu::Key::Select);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::RestoreDefaults && m.page() == PauseMenu::Page::Main && m.selected() == 6);
    // Quit Game asks first; Cancel is selected, so Enter twice does not quit; Esc cancels; Confirm quits
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 7);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Confirm && m.selected() == 0);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 7);   // Cancel: back to the menu
    m.key(PauseMenu::Key::Select);
    CHECK(m.key(PauseMenu::Key::Back) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 7);   // Esc = cancel
    m.key(PauseMenu::Key::Select);
    m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 1);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::Quit);
}

TEST(pause_menu_mouse_selects_on_hover_activates_on_click_and_ignores_the_rest) {
    PauseMenu m;
    m.show();
    for (int i = 0; i < 3; ++i) {
        const POINT p = mainItem(i);
        CHECK(m.itemAt(p.x, p.y) == i);
        m.pointerMove(p.x, p.y);
        CHECK(m.selected() == i);
    }
    CHECK(m.itemAt(5, 5) == -1 && m.itemAt(140, 40) == -1 && m.itemAt(140, 162) == -1 && m.itemAt(-1, -1) == -1 && m.itemAt(2, 76) == -1);
    m.pointerMove(5, 5);
    CHECK(m.selected() == 2);   // moving over nothing keeps the selection
    CHECK(m.pointerClick(5, 5) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main);   // a click outside the entries does nothing
    // click Graphics Settings, then the border entry, then Back
    CHECK(m.pointerClick(mainItem(2).x, mainItem(2).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Graphics);
    CHECK(m.pointerClick(frameCounterItem().x, frameCounterItem().y) == PauseMenu::Action::ToggleFrameCounter);
    CHECK(m.pointerClick(graphicsItem(0).x, graphicsItem(0).y) == PauseMenu::Action::NextDisplayMode);
    CHECK(m.pointerClick(graphicsItem(1).x, graphicsItem(1).y) == PauseMenu::Action::NextResolution);
    CHECK(m.pointerClick(graphicsItem(2).x, graphicsItem(2).y) == PauseMenu::Action::ToggleBorders);
    CHECK(m.pointerClick(graphicsItem(3).x, graphicsItem(3).y) == PauseMenu::Action::NextBackground);
    CHECK(m.pointerClick(graphicsItem(4).x, graphicsItem(4).y) == PauseMenu::Action::NextColourMode);
    CHECK(m.pointerClick(graphicsItem(5).x, graphicsItem(5).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Crt);   // CRT Filter opens its page
    {
        const auto crtItem = [&](int i) { return m.itemCenter(i); };
        CHECK(m.pointerClick(crtItem(0).x, crtItem(0).y) == PauseMenu::Action::NextCrtPreset);
        CHECK(m.pointerClick(crtItem(3).x, crtItem(3).y) == PauseMenu::Action::CrtOptionStep && m.crtOption() == app::CrtOption::Transition);
        CHECK(m.pointerClick(crtItem(10).x, crtItem(10).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Graphics);
    }
    CHECK(m.pointerClick(graphicsItem(7).x, graphicsItem(7).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main);   // Back
    // Quit Game -> Cancel by mouse, Quit Game -> Confirm by mouse
    CHECK(m.pointerClick(mainItem(7).x, mainItem(7).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Confirm);
    CHECK(m.pointerClick(confirmItem(0).x, confirmItem(0).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main);
    CHECK(m.pointerClick(mainItem(4).x, mainItem(4).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Controls);   // Controls by mouse, and its two entries
    CHECK(m.pointerClick(m.itemCenter(0).x, m.itemCenter(0).y) == PauseMenu::Action::None && m.controlsDevice() == 1);
    CHECK(m.pointerClick(m.itemCenter(2).x, m.itemCenter(2).y) == PauseMenu::Action::NextVibration && m.page() == PauseMenu::Page::Controls);   // the Vibration entry by mouse
    CHECK(m.pointerClick(m.itemCenter(3).x, m.itemCenter(3).y) == PauseMenu::Action::NextLightbar && m.page() == PauseMenu::Page::Controls);   // the Light Bar entry by mouse
    CHECK(m.pointerClick(m.itemCenter(4).x, m.itemCenter(4).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main);
    // the Achievements page by mouse: the first rows are on the screen, the rows scrolled out are not there to click
    CHECK(m.pointerClick(mainItem(5).x, mainItem(5).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Achievements);
    CHECK(m.pointerClick(m.itemCenter(2).x, m.itemCenter(2).y) == PauseMenu::Action::None && m.selected() == 2);
    CHECK(m.itemAt(m.itemCenter(0).x, m.itemCenter(7).y) == 7 && m.itemAt(140, 8 * 14 + 4) == -1);   // (row 14 is under the list)
    m.key(PauseMenu::Key::Back);
    CHECK(m.pointerClick(mainItem(6).x, mainItem(6).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::RestoreConfirm);   // Restore Defaults by mouse: NO, then YES
    CHECK(m.pointerClick(confirmItem(0).x, confirmItem(0).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main);
    m.pointerClick(mainItem(6).x, mainItem(6).y);
    CHECK(m.pointerClick(confirmItem(1).x, confirmItem(1).y) == PauseMenu::Action::RestoreDefaults && m.page() == PauseMenu::Page::Main);
    m.pointerClick(mainItem(7).x, mainItem(7).y);
    CHECK(m.pointerClick(confirmItem(1).x, confirmItem(1).y) == PauseMenu::Action::Quit);
    // New Game by mouse: NO goes back, YES asks the program to start over and hides the menu
    m.show();
    CHECK(m.pointerClick(mainItem(1).x, mainItem(1).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::NewGameConfirm);
    CHECK(m.pointerClick(confirmItem(0).x, confirmItem(0).y) == PauseMenu::Action::None && m.page() == PauseMenu::Page::Main && m.selected() == 1);
    m.pointerClick(mainItem(1).x, mainItem(1).y);
    CHECK(m.pointerClick(confirmItem(1).x, confirmItem(1).y) == PauseMenu::Action::NewGame && !m.open());
    // Resume by mouse
    m.show();
    CHECK(m.pointerClick(mainItem(0).x, mainItem(0).y) == PauseMenu::Action::Resume && !m.open());
}

TEST(pause_menu_draws_inside_its_panel_with_the_apple_ii_font_and_marks_the_selection) {
    core::CharacterRom rom;
    if (!loadFont(rom)) return;
    PauseMenu m;
    std::vector<std::uint8_t> closed;
    PauseMenu::View view;
    m.render(rom, view, closed);
    CHECK(closed.size() == 280u * 192u);
    std::size_t lit = 0;
    for (auto v : closed) lit += v;
    CHECK(lit == 0);   // closed: nothing
    m.show();
    std::vector<std::uint8_t> a, b;
    m.render(rom, view, a);
    m.key(PauseMenu::Key::Down);
    m.render(rom, view, b);
    std::size_t outside = 0, inside = 0, differ = 0;
    for (int y = 0; y < 192; ++y)
        for (int x = 0; x < 280; ++x) {
            const bool in = x >= PauseMenu::kPanelX && x < PauseMenu::kPanelX + PauseMenu::kPanelW && y >= PauseMenu::kPanelY && y < PauseMenu::kPanelY + PauseMenu::kPanelH;
            const std::uint8_t v = a[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)];
            if (!in) outside += v;
            else inside += v;
            differ += v != b[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)];
        }
    std::printf("    menu: %zu lit pixels inside the panel, %zu outside, %zu change with the selection\n", inside, outside, differ);
    CHECK(outside == 0 && inside > 600);
    CHECK(differ > 200);   // moving the selection redraws two highlighted bands
    // the graphics page shows the border state
    PauseMenu g;
    g.show();
    g.key(PauseMenu::Key::Down);
    g.key(PauseMenu::Key::Select);
    std::vector<std::uint8_t> on, off;
    PauseMenu::View viewOn, viewOff, viewMode;
    viewOff.borders = false;
    viewMode.displayMode = app::DisplayMode::Windowed;
    std::vector<std::uint8_t> mode;
    g.render(rom, viewOn, on);
    g.render(rom, viewOff, off);
    g.render(rom, viewMode, mode);
    CHECK(on != off);       // the border state is shown
    CHECK(on != mode);      // the display mode is shown
}

TEST(pause_gate_holds_the_game_and_no_time_is_made_up_afterwards) {
    core::CycleClock clock;
    app::PauseGate gate;
    int paused = 0, resumed = 0;
    gate.onPause = [&] { ++paused; };
    gate.onResume = [&] { ++resumed; };
    std::int64_t now = 1'000'000'000, ran = 0;
    clock.start(now);
    const auto runFor = [&](std::int64_t ms, bool menuOpen) {
        for (std::int64_t t = 0; t < ms; ++t) {
            now += 1'000'000;
            if (gate.update(menuOpen, now, clock)) continue;   // the game loop's "continue"
            ran += clock.cyclesDue(now);
        }
    };
    runFor(100, false);
    const std::int64_t before = ran;
    runFor(5000, true);   // five seconds in the menu
    CHECK(ran == before && gate.held() && paused == 1 && resumed == 0);   // not one cycle earned
    runFor(100, false);
    CHECK(!gate.held() && resumed == 1);
    // 200 ms of running time in total; the five seconds are not made up (no fast-forward after resume)
    const std::int64_t exact = clock.cyclesIn(200'000'000);
    std::printf("    cycles run %lld, exact for 200 ms %lld, skipped %lld\n", static_cast<long long>(ran), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(ran >= exact - 2000 && ran <= exact);
    CHECK(clock.skipped() == 0);
    runFor(10, false);
    CHECK(paused == 1 && resumed == 1);   // the hooks fire once per change
}

TEST(pause_menu_in_the_window_esc_opens_it_the_game_never_sees_the_keys_and_it_closes_again) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    if (haveFont) w.setMenuFont(rom);
    const hires::Page page = busyPage();
    w.setPage(page);
    CHECK(!w.menuOpen());
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(w.hwnd(), WM_CHAR, 0x1B, 0);   // the character message that goes with it
    CHECK(w.menuOpen());
    CHECK(!w.popKey().has_value());   // Esc is not an Apple II key any more
    // while open, the game gets nothing, whatever is pressed
    for (unsigned vk : {unsigned(VK_UP), unsigned(VK_DOWN), unsigned(VK_DOWN), unsigned(VK_UP), unsigned(VK_LEFT), unsigned(VK_RIGHT), unsigned('A'), unsigned('Z')}) SendMessageW(w.hwnd(), WM_KEYDOWN, vk, 1);
    SendMessageW(w.hwnd(), WM_CHAR, 'a', 0);
    SendMessageW(w.hwnd(), WM_CHAR, 0x0D, 0);
    CHECK(!w.popKey().has_value());
    // the picture while open: the game at a quarter of its brightness outside the panel, the panel black with white text
    if (w.usesDirect3d()) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        std::array<std::uint32_t, 280 * 192> game{};
        video::renderArgb(page, game);
        std::size_t dimmedOk = 0, dimmedTotal = 0, panelWhite = 0;
        for (int y = 0; y < 192; ++y)
            for (int x = 0; x < 280; ++x) {
                const bool in = x >= PauseMenu::kPanelX && x < PauseMenu::kPanelX + PauseMenu::kPanelW && y >= PauseMenu::kPanelY && y < PauseMenu::kPanelY + PauseMenu::kPanelH;
                const std::uint32_t v = got[static_cast<std::size_t>(y * 3 + 1) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x * 3 + 1)] & 0xFFFFFF;
                if (in) {
                    panelWhite += v == 0xFFFFFF;
                } else {
                    ++dimmedTotal;
                    dimmedOk += v == (((game[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] & 0xFCFCFC) >> 2) & 0xFFFFFF);
                }
            }
        std::printf("    open: %zu of %zu pixels outside the panel are the game at 1/4 brightness, %zu white pixels in the panel\n", dimmedOk, dimmedTotal, panelWhite);
        CHECK(dimmedOk == dimmedTotal);
        if (haveFont) CHECK(panelWhite > 600);
    }
    // Esc closes it again: the picture is exactly the game's, and keys reach the game again
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen());
    if (w.usesDirect3d()) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(differences(got, expected(page, cw, ch)) == 0);
    }
    SendMessageW(w.hwnd(), WM_CHAR, 'a', 0);
    const auto k = w.popKey();
    CHECK(k.has_value() && *k == 0xC1);
    // holding Esc down opens and closes it once, not repeatedly
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    for (int i = 0; i < 5; ++i) SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, (1 << 30) | 1);
    CHECK(w.menuOpen());
}

TEST(pause_menu_in_the_window_mouse_keyboard_graphics_page_and_quit_with_confirmation) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const HWND h = w.hwnd();
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen());
    // mouse: Graphics Settings, then the border entry toggles the window frame
    CHECK(w.borders());
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, mainItem(2).x, mainItem(2).y));
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(2).x, graphicsItem(2).y));
    CHECK(!w.borders() && w.menuOpen());
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(2).x, graphicsItem(2).y));
    CHECK(w.borders());
    // the mouse works at another window size too (the picture position is mapped through the viewport)
    SetWindowPos(h, nullptr, 0, 0, 1100, 800, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(20);
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(7).x, graphicsItem(7).y));   // Back
    SendMessageW(h, WM_MOUSEMOVE, 0, clientPos(h, mainItem(7).x, mainItem(7).y));
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, mainItem(7).x, mainItem(7).y));    // Quit Game: asks first
    CHECK(w.ok() && w.menuOpen());
    SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, confirmItem(0).x, confirmItem(0).y));    // NO
    CHECK(w.ok() && w.menuOpen());
    // keyboard, from a fresh menu: Down, Down, Enter (asks), Enter (Cancel), Up, Up, then Resume by Enter
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);   // back to the game
    CHECK(!w.menuOpen());
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);   // and open again: Resume is selected
    CHECK(w.menuOpen());
    for (int i = 0; i < 7; ++i) SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);   // Quit Game
    CHECK(w.menuOpen());
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // NO
    CHECK(w.menuOpen() && w.ok());
    for (int i = 0; i < 7; ++i) SendMessageW(h, WM_KEYDOWN, VK_UP, 1);
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Resume
    CHECK(!w.menuOpen());
    // Esc, Quit Game, Confirm: the window closes (the program then ends in the normal order)
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(h, WM_KEYDOWN, VK_UP, 1);
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Quit Game (wrapped round from Resume)
    SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);     // YES
    CHECK(w.ok());
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);
    pump(100);
    CHECK(!w.ok());   // WM_CLOSE was handled: the window is gone
}

TEST(pause_menu_borderless_window_lets_the_mouse_through_while_open_and_full_screen_hides_the_pointer) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    w.setBorders(false);
    pump(20);
    RECT wr{};
    GetWindowRect(w.hwnd(), &wr);
    const LPARAM mid = MAKELPARAM(static_cast<short>((wr.left + wr.right) / 2), static_cast<short>((wr.top + wr.bottom) / 2));
    CHECK(SendMessageW(w.hwnd(), WM_NCHITTEST, 0, mid) == HTCAPTION);   // the picture moves the window
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(SendMessageW(w.hwnd(), WM_NCHITTEST, 0, mid) == HTCLIENT);    // the menu needs the clicks
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(SendMessageW(w.hwnd(), WM_NCHITTEST, 0, mid) == HTCAPTION);
    // full screen: the pointer is hidden until the menu is open
    w.setFullscreen(true);
    pump(30);
    CHECK(SendMessageW(w.hwnd(), WM_SETCURSOR, reinterpret_cast<WPARAM>(w.hwnd()), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)) == TRUE);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(SendMessageW(w.hwnd(), WM_SETCURSOR, reinterpret_cast<WPARAM>(w.hwnd()), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)) != TRUE);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    w.setFullscreen(false);
}

TEST(pause_audio_stands_still_and_continues_from_the_same_sample) {
    app::AudioOutput audio;
    if (!audio.open(44100)) {
        std::printf("    SKIPPED (no audio device)\n");
        return;
    }
    // one second of a tone, played: after half a second of play and a pause of one second, the sound still has about half a second left
    core::Pcm tone;
    tone.sampleRate = 44100;
    tone.samples.assign(44100, 0);   // silence is enough: the position is what is measured
    audio.play(tone);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    audio.pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    CHECK(audio.busy());              // paused: still not finished although 1.5 s have passed
    audio.resume();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(audio.busy());              // about 200 ms are left
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(!audio.busy());             // done: it finished about 1 s later than it would have without the pause
    audio.close();
}

TEST(pause_menu_only_while_a_game_is_running_esc_does_nothing_before_that) {
    GameWindowOptions o{3, false};
    o.menuAllowed = false;   // as the program starts: boot menus, attract loop, prompts
    GameWindow w(o);
    CHECK(w.ok());
    if (!w.ok()) return;
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(w.hwnd(), WM_CHAR, 0x1B, 0);
    CHECK(!w.menuOpen());
    CHECK(!w.popKey().has_value());   // and the original Esc pause does not come back either
    SendMessageW(w.hwnd(), WM_CHAR, 'a', 0);   // other keys still reach the program (the boot menus need them)
    CHECK(w.popKey().has_value());
    for (unsigned vk : {unsigned(VK_UP), unsigned(VK_DOWN), unsigned(VK_RETURN)}) SendMessageW(w.hwnd(), WM_KEYDOWN, vk, 1);
    SendMessageW(w.hwnd(), WM_CHAR, 0x0D, 0);
    CHECK(w.popKey().has_value() && !w.menuOpen());   // Enter etc. are ordinary keys here
    w.setMenuAllowed(true);                           // a game starts
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen());
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen());
    w.setMenuAllowed(false);                          // the game is over
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen());
    w.setMenuAllowed(true);                           // a menu that is open when the game ends is closed
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen());
    w.setMenuAllowed(false);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_DOWN, 1);
    CHECK(!w.menuOpen());
}

// ---- TASK-034-4: display mode (Fullscreen / Borderless Fullscreen / Windowed) and the settings that keep it ----
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

using app::DisplayMode;
using app::Settings;
using app::SettingsStore;

std::string fileText(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
}

RECT monitorRectOf(HWND h) {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

std::filesystem::path scratchDir(const char* name) {
    const std::filesystem::path d = std::filesystem::temp_directory_path() / (std::string("pacman_display_test_") + name);
    std::filesystem::remove_all(d);
    std::filesystem::create_directories(d);
    return d;
}

}  // namespace

TEST(display_mode_windowed_and_borderless_fullscreen_switch_back_and_forth_exactly) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(w.displayMode() == DisplayMode::Windowed && !w.fullscreen());
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1000, 700);
    SetWindowPos(w.hwnd(), nullptr, 100, 80, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(30);
    const POINT o0 = clientOrigin(w.hwnd());
    for (int round = 0; round < 4; ++round) {
        // Borderless Fullscreen: the desktop's own resolution, the picture centred at the largest whole scale
        w.setDisplayMode(DisplayMode::Borderless);
        pump(60);
        CHECK(w.displayMode() == DisplayMode::Borderless && w.fullscreen());
        const RECT mon = monitorRectOf(w.hwnd());
        RECT wr{};
        GetWindowRect(w.hwnd(), &wr);
        CHECK(wr.left == mon.left && wr.top == mon.top && wr.right == mon.right && wr.bottom == mon.bottom);
        CHECK(clientSize(w.hwnd()).cx == mon.right - mon.left && clientSize(w.hwnd()).cy == mon.bottom - mon.top);   // native resolution, not one of a list
        CHECK(IsWindowVisible(w.hwnd()) != FALSE);
        if (w.usesDirect3d()) {
            std::vector<std::uint32_t> got;
            int cw = 0, ch = 0;
            CHECK(w.captureFrame(got, cw, ch));
            CHECK(cw == mon.right - mon.left && ch == mon.bottom - mon.top && differences(got, expected(page, cw, ch)) == 0);
        }
        // and back: exactly the window the user had (same picture area, same place), the same frame, still shown
        w.setDisplayMode(DisplayMode::Windowed);
        pump(60);
        CHECK(w.displayMode() == DisplayMode::Windowed && !w.fullscreen() && IsWindowVisible(w.hwnd()) != FALSE);
        CHECK(clientSize(w.hwnd()).cx == 1000 && clientSize(w.hwnd()).cy == 700 && clientOrigin(w.hwnd()).x == o0.x && clientOrigin(w.hwnd()).y == o0.y);
        CHECK((GetWindowLongW(w.hwnd(), GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
        if (w.usesDirect3d()) {
            std::vector<std::uint32_t> got;
            int cw = 0, ch = 0;
            CHECK(w.captureFrame(got, cw, ch));
            CHECK(cw == 1000 && ch == 700 && differences(got, expected(page, cw, ch)) == 0);
        }
    }
    // the same mode twice does nothing harmful
    w.setDisplayMode(DisplayMode::Windowed);
    w.setDisplayMode(DisplayMode::Windowed);
    CHECK(clientSize(w.hwnd()).cx == 1000 && clientSize(w.hwnd()).cy == 700);
    w.setDisplayMode(DisplayMode::Borderless);
    w.setDisplayMode(DisplayMode::Borderless);
    pump(60);
    CHECK(w.fullscreen());
    w.setDisplayMode(DisplayMode::Windowed);
    pump(60);
    CHECK(clientSize(w.hwnd()).cx == 1000 && clientSize(w.hwnd()).cy == 700);
}

TEST(display_mode_f11_and_alt_enter_go_between_the_window_and_borderless_fullscreen) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(w.handleHotkey(VK_F11, false, false));
    pump(60);
    CHECK(w.displayMode() == DisplayMode::Borderless && w.fullscreen());
    CHECK(w.handleHotkey(VK_RETURN, false, true));
    pump(60);
    CHECK(w.displayMode() == DisplayMode::Windowed && !w.fullscreen());
}

TEST(display_mode_is_changed_from_the_pause_menu_with_keys_and_mouse_and_the_menu_stays) {
    const CursorParked parked;
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    if (haveFont) w.setMenuFont(rom);
    const HWND h = w.hwnd();
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
    SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Graphics Settings; "Frame Counter" is the first entry
    SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);     // Display Mode
    CHECK(w.menuOpen() && w.displayMode() == DisplayMode::Windowed);
    SendMessageW(h, WM_KEYDOWN, VK_LEFT, 1);     // the other mode: Windowed -> Borderless Fullscreen
    pump(60);
    CHECK(w.displayMode() == DisplayMode::Borderless && w.fullscreen() && w.menuOpen());
    // the menu is drawn on the full screen picture too
    if (w.usesDirect3d() && haveFont) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        const app::Viewport vp = app::computeViewport(cw, ch);
        std::size_t white = 0;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) white += (got[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF) == 0xFFFFFF && x >= vp.x && x < vp.x + vp.w && y >= vp.y && y < vp.y + vp.h;
        CHECK(white > 600u * static_cast<std::size_t>(vp.scale) * static_cast<std::size_t>(vp.scale) / 2);
    }
    SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);    // Borderless -> Windowed
    pump(60);
    CHECK(w.displayMode() == DisplayMode::Windowed && !w.fullscreen());
    SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Enter: Windowed -> Borderless Fullscreen
    pump(60);
    CHECK(w.displayMode() == DisplayMode::Borderless && w.fullscreen() && w.menuOpen());
    // the mouse: click the Display Mode entry until it is the window again
    const POINT entry = graphicsItem(0);
    for (int i = 0; i < 2 && w.displayMode() != DisplayMode::Windowed; ++i) {
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, entry.x, entry.y));
        pump(300);
    }
    CHECK(w.displayMode() == DisplayMode::Windowed && !w.fullscreen() && w.menuOpen());
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen());
}

TEST(display_settings_are_saved_when_they_change_and_restored_at_the_next_start) {
    const auto dir = scratchDir("restore");
    const std::filesystem::path file = dir / "settings.ini";
    SettingsStore store(file.wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;   // the tests must not start in full screen
    POINT origin{0, 0};
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, start);
        setClient(w.hwnd(), 1000, 700);
        SetWindowPos(w.hwnd(), nullptr, 150, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        pump(40);
        w.setBorders(false);
        pump(40);
        CHECK(fileText(file).find("window_borders=0") != std::string::npos);   // written at once, not only on exit
        setClient(w.hwnd(), 900, 600);
        pump(40);
        origin = clientOrigin(w.hwnd());
        w.setDisplayMode(DisplayMode::Borderless);
        pump(100);
        CHECK(fileText(file).find("display_mode=borderless") != std::string::npos);
        // the window is closed while in full screen: the window as the user had it is what is kept
    }
    const Settings kept = store.load();
    std::printf("    kept: mode %s, borders %d, window %d,%d %dx%d\n", app::displayModeKey(kept.displayMode), kept.windowBorders, kept.windowX, kept.windowY, kept.windowW, kept.windowH);
    CHECK(kept.displayMode == DisplayMode::Borderless && !kept.windowBorders && kept.hasWindowRect);
    CHECK(kept.windowW == 900 && kept.windowH == 600 && kept.windowX == origin.x && kept.windowY == origin.y);
    {   // the next start: the same mode, frame, size and place
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        Settings s = kept;
        s.displayMode = DisplayMode::Windowed;
        w.attachSettings(&store, s);
        pump(60);
        CHECK(w.displayMode() == DisplayMode::Windowed && !w.borders());
        CHECK(clientSize(w.hwnd()).cx == 900 && clientSize(w.hwnd()).cy == 600 && clientOrigin(w.hwnd()).x == origin.x && clientOrigin(w.hwnd()).y == origin.y);
        w.setDisplayMode(DisplayMode::Borderless);
        pump(60);
        w.setDisplayMode(DisplayMode::Windowed);
        pump(100);
        CHECK(clientSize(w.hwnd()).cx == 900 && clientSize(w.hwnd()).cy == 600 && clientOrigin(w.hwnd()).x == origin.x && clientOrigin(w.hwnd()).y == origin.y);   // and back from full screen to the same place
    }
    {   // the saved display mode itself is what the program starts in
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, store.load());
        pump(100);
        CHECK(w.displayMode() == DisplayMode::Windowed);   // the second window above ended in Windowed
        w.setDisplayMode(DisplayMode::Borderless);
    }
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, store.load());
        pump(100);
        CHECK(w.displayMode() == DisplayMode::Borderless && w.fullscreen());
    }
    std::filesystem::remove_all(dir);
}

TEST(display_settings_with_a_window_place_that_no_longer_exists_are_made_reachable) {
    const auto dir = scratchDir("offscreen");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings s;
    s.displayMode = DisplayMode::Windowed;
    s.hasWindowRect = true;
    s.windowX = 40000;   // a monitor that is not there any more
    s.windowY = -9000;
    s.windowW = 600;
    s.windowH = 400;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, s);
        pump(60);
        RECT wr{};
        GetWindowRect(w.hwnd(), &wr);
        CHECK(MonitorFromRect(&wr, MONITOR_DEFAULTTONULL) != nullptr);   // on a monitor
        CHECK(clientSize(w.hwnd()).cx == 600 && clientSize(w.hwnd()).cy == 400);
    }
    s.windowX = 100;
    s.windowY = 100;
    s.windowW = 9000;   // larger than any screen
    s.windowH = 7000;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, s);
        pump(60);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(w.hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
        RECT wr{};
        GetWindowRect(w.hwnd(), &wr);
        CHECK(wr.right - wr.left <= mi.rcWork.right - mi.rcWork.left && wr.bottom - wr.top <= mi.rcWork.bottom - mi.rcWork.top);   // cut to the work area
        CHECK(clientSize(w.hwnd()).cx >= 140 && clientSize(w.hwnd()).cy >= 96);
    }
    s.windowW = 3;   // smaller than a window may be
    s.windowH = 2;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, s);
        pump(60);
        CHECK(clientSize(w.hwnd()).cx >= 140 && clientSize(w.hwnd()).cy >= 96);
    }
    std::filesystem::remove_all(dir);
}

TEST(display_mode_changes_while_the_game_runs_leave_the_game_and_its_clock_untouched) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int changes = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        const DisplayMode order[2] = {DisplayMode::Borderless, DisplayMode::Windowed};
        while (!done) {
            if (disturb) {
                w.setDisplayMode(order[res.changes % 2]);
                ++res.changes;
            }
            pump(20);
        }
        worker.join();
        if (w.displayMode() != DisplayMode::Windowed) w.setDisplayMode(DisplayMode::Windowed);
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks; %d display mode changes while it ran; page equal %d\n", kTicks, disturbed.changes, plain.page == disturbed.page);
    CHECK(disturbed.changes >= 3);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
    // and the clock
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 1'000'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    const DisplayMode order[2] = {DisplayMode::Borderless, DisplayMode::Windowed};
    int changes = 0;
    while (!done) {
        w.setDisplayMode(order[changes++ % 2]);
        pump(120);
    }
    worker.join();
    if (w.displayMode() != DisplayMode::Windowed) w.setDisplayMode(DisplayMode::Windowed);
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d display mode changes in 1 s; cycles handed out %lld, exact %lld, skipped %lld\n", changes, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(changes >= 4);
    CHECK(handed == exact && clock.skipped() == 0);
}

// ---- TASK-034-5: Resolution ----
#include "../src/app/resolutions.h"

TEST(resolution_list_every_size_keeps_the_280_by_192_picture_unstretched_and_centred) {
    struct Want { int w, h, scale; };
    // the whole-number scale that fits, from the specification's list (21:9, 16:9, 16:10, 4:3)
    const Want want[] = {{640, 480, 2}, {800, 600, 2}, {1024, 768, 3}, {1280, 960, 4}, {1600, 1200, 5}, {1280, 720, 3}, {1366, 768, 4}, {1600, 900, 4}, {1920, 1080, 5}, {2560, 1440, 7},
                         {3840, 2160, 11}, {1280, 800, 4}, {1440, 900, 4}, {1680, 1050, 5}, {1920, 1200, 6}, {2560, 1600, 8}, {2560, 1080, 5}, {3440, 1440, 7}, {3840, 1600, 8}, {5120, 2160, 11}};
    CHECK(app::kResolutionCount == 20);
    for (int i = 0; i < app::kResolutionCount; ++i) {
        const app::Resolution& r = app::kResolutions[i];
        CHECK(r.w == want[i].w && r.h == want[i].h);
        const app::Viewport v = app::computeViewport(r.w, r.h);
        const bool ok = v.scale == want[i].scale && v.w == 280 * v.scale && v.h == 192 * v.scale;   // every Apple pixel an exact block: not stretched
        if (!ok) std::printf("    %dx%d: scale %d (wanted %d)\n", r.w, r.h, v.scale, want[i].scale);
        CHECK(ok);
        CHECK(v.x >= 0 && v.y >= 0 && v.x + v.w <= r.w && v.y + v.h <= r.h);
        CHECK(std::abs(v.x - (r.w - v.x - v.w)) <= 1 && std::abs(v.y - (r.h - v.y - v.h)) <= 1);   // centred, bars on both sides
        CHECK(app::resolutionIndex(r.w, r.h) == i);
    }
    CHECK(app::resolutionIndex(1920, 1081) == -1 && app::resolutionIndex(0, 0) == -1);
    CHECK(app::resolutionLabel(1920, 1080) == "1920X1080 (16:9)" && app::resolutionLabel(3440, 1440) == "3440X1440 (21:9)" && app::resolutionLabel(1680, 1050) == "1680X1050 (16:10)" && app::resolutionLabel(1024, 768) == "1024X768 (4:3)");
    CHECK(app::resolutionLabel(777, 555) == "CUSTOM 777X555");
    // the cycle: only sizes the display can show, round the list in both directions, from a custom size the first / last that fits
    const auto all = [](int) { return true; };
    CHECK(app::nextResolution(0, 1, all) == 1 && app::nextResolution(19, 1, all) == 0 && app::nextResolution(0, -1, all) == 19 && app::nextResolution(5, -1, all) == 4);
    CHECK(app::nextResolution(-1, 1, all) == 0 && app::nextResolution(-1, -1, all) == 19);
    const auto narrow = [](int i) { return app::kResolutions[i].w <= 1366; };   // a display that is 1366 wide: 640x480, 800x600, 1024x768, 1280x960, 1280x720, 1366x768, 1280x800
    CHECK(app::nextResolution(-1, 1, narrow) == 0 && app::nextResolution(3, 1, narrow) == 5 && app::nextResolution(6, 1, narrow) == 11 && app::nextResolution(11, 1, narrow) == 0);
    CHECK(app::nextResolution(0, -1, narrow) == 11 && app::nextResolution(-1, -1, narrow) == 11);
    CHECK(app::nextResolution(3, 1, [](int) { return false; }) == -1 && app::nextResolution(-1, 1, [](int) { return false; }) == -1);   // nothing fits: nothing chosen
}

TEST(resolution_in_the_window_each_size_that_fits_is_exact_and_one_that_does_not_is_refused) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(w.hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
    int fitted = 0, refused = 0;
    for (int i = 0; i < app::kResolutionCount; ++i) {
        const app::Resolution& r = app::kResolutions[i];
        const SIZE before = clientSize(w.hwnd());
        const POINT originBefore = clientOrigin(w.hwnd());
        const bool fits = w.resolutionFits(r.w, r.h);
        const bool done = w.setResolution(r.w, r.h);
        pump(20);
        CHECK(done == fits);
        if (done) {
            ++fitted;
            CHECK(clientSize(w.hwnd()).cx == r.w && clientSize(w.hwnd()).cy == r.h);
            RECT wr{};
            GetWindowRect(w.hwnd(), &wr);
            CHECK(wr.left >= mi.rcWork.left && wr.top >= mi.rcWork.top && wr.right <= mi.rcWork.right && wr.bottom <= mi.rcWork.bottom);   // all of the window on the monitor
            const GameWindow::RenderInfo ri = w.renderInfo();
            CHECK(ri.displayW == r.w && ri.displayH == r.h && ri.gameW == 280 && ri.gameH == 192);   // display resolution and game resolution are different things
            CHECK(ri.viewport.w == 280 * ri.viewport.scale && ri.viewport.h == 192 * ri.viewport.scale);
            if (w.usesDirect3d()) {
                std::vector<std::uint32_t> got;
                int cw = 0, ch = 0;
                CHECK(w.captureFrame(got, cw, ch));
                CHECK(cw == r.w && ch == r.h && differences(got, expected(page, cw, ch)) == 0);
            }
            std::printf("    %s: picture area %d x %d, scale %d\n", app::resolutionLabel(r.w, r.h).c_str(), r.w, r.h, w.renderInfo().viewport.scale);
        } else {
            ++refused;   // the display cannot show it: nothing changed
            CHECK(clientSize(w.hwnd()).cx == before.cx && clientSize(w.hwnd()).cy == before.cy && clientOrigin(w.hwnd()).x == originBefore.x && clientOrigin(w.hwnd()).y == originBefore.y);
            std::printf("    %s: does not fit this monitor (work area %ld x %ld): refused, window unchanged\n", app::resolutionLabel(r.w, r.h).c_str(), mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);
        }
    }
    CHECK(fitted + refused == app::kResolutionCount && fitted >= 2);
    CHECK(!w.setResolution(10, 10) && !w.setResolution(0, 0) && !w.setResolution(-5, 900));   // below a half-size picture / nonsense
    // Borderless Fullscreen: the desktop's own resolution; a listed one is not forced on it
    w.setDisplayMode(DisplayMode::Borderless);
    pump(60);
    const GameWindow::RenderInfo nat = w.renderInfo();
    CHECK(nat.displayW == mi.rcMonitor.right - mi.rcMonitor.left && nat.displayH == mi.rcMonitor.bottom - mi.rcMonitor.top);
    CHECK(!w.setResolution(1280, 720));
    w.cycleResolution(1);
    CHECK(w.renderInfo().displayW == nat.displayW && w.renderInfo().displayH == nat.displayH && w.fullscreen());
    w.setDisplayMode(DisplayMode::Windowed);
}

TEST(resolution_cycling_goes_round_the_sizes_that_fit_and_a_custom_size_is_labelled) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    std::vector<int> fits;
    for (int i = 0; i < app::kResolutionCount; ++i)
        if (w.resolutionFits(app::kResolutions[i].w, app::kResolutions[i].h)) fits.push_back(i);
    CHECK(fits.size() >= 2);
    if (fits.size() < 2) return;
    setClient(w.hwnd(), 777, 555);   // a size dragged by hand
    pump(20);
    const auto current = [&] { return app::resolutionIndex(clientSize(w.hwnd()).cx, clientSize(w.hwnd()).cy); };
    CHECK(current() == -1);
    w.cycleResolution(1);
    pump(20);
    CHECK(current() == fits.front());   // from a custom size: the first that fits
    for (std::size_t k = 1; k < fits.size(); ++k) {
        w.cycleResolution(1);
        pump(20);
        CHECK(current() == fits[k]);
    }
    w.cycleResolution(1);
    pump(20);
    CHECK(current() == fits.front());   // round
    w.cycleResolution(-1);
    pump(20);
    CHECK(current() == fits.back());    // and backwards
    setClient(w.hwnd(), 777, 555);
    pump(20);
    w.cycleResolution(-1);
    pump(20);
    CHECK(current() == fits.back());    // from a custom size backwards: the last that fits
}

TEST(resolution_is_changed_from_the_pause_menu_and_kept_in_the_settings) {
    const CursorParked parked;
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    const auto dir = scratchDir("resolution");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;
    int chosenW = 0, chosenH = 0;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        if (haveFont) w.setMenuFont(rom);
        w.attachSettings(&store, start);
        const HWND h = w.hwnd();
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Graphics Settings
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);     // Display Mode
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);     // Resolution
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);
        pump(40);
        CHECK(w.menuOpen());
        const SIZE s1 = clientSize(h);
        CHECK(app::resolutionIndex(s1.cx, s1.cy) >= 0);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Enter = next, too
        pump(40);
        const SIZE s2 = clientSize(h);
        CHECK(app::resolutionIndex(s2.cx, s2.cy) >= 0 && (s2.cx != s1.cx || s2.cy != s1.cy));
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(1).x, graphicsItem(1).y));   // a click: next
        pump(40);
        const SIZE s3 = clientSize(h);
        CHECK(app::resolutionIndex(s3.cx, s3.cy) >= 0 && (s3.cx != s2.cx || s3.cy != s2.cy));
        SendMessageW(h, WM_KEYDOWN, VK_LEFT, 1);     // previous: back to the second
        pump(40);
        CHECK(clientSize(h).cx == s2.cx && clientSize(h).cy == s2.cy);
        chosenW = s2.cx;
        chosenH = s2.cy;
        CHECK(w.menuOpen());   // the game stays paused behind the menu the whole time
        // the picture of the menu at the new size is the picture at that size (the menu is drawn into the game picture)
        if (w.usesDirect3d()) {
            std::vector<std::uint32_t> got;
            int cw = 0, ch = 0;
            CHECK(w.captureFrame(got, cw, ch));
            CHECK(cw == chosenW && ch == chosenH);
        }
        const Settings s = store.load();
        CHECK(s.hasWindowRect && s.windowW == chosenW && s.windowH == chosenH);   // written at once
    }
    {   // the next start comes up at that resolution
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, store.load());
        pump(40);
        CHECK(w.displayMode() == DisplayMode::Windowed && clientSize(w.hwnd()).cx == chosenW && clientSize(w.hwnd()).cy == chosenH);
    }
    std::filesystem::remove_all(dir);
}

TEST(resolution_changes_while_the_game_runs_leave_the_game_and_its_clock_untouched) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int changes = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        while (!done) {
            if (disturb) {
                w.cycleResolution(1);
                ++res.changes;
            }
            pump(5);
        }
        worker.join();
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks; %d resolution changes while it ran; page equal %d\n", kTicks, disturbed.changes, plain.page == disturbed.page);
    CHECK(disturbed.changes >= 6);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int changes = 0;
    while (!done) {
        w.cycleResolution(1);
        ++changes;
        pump(15);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d resolution changes in 0.8 s; cycles handed out %lld, exact %lld, skipped %lld\n", changes, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(changes >= 10);
    CHECK(handed == exact && clock.skipped() == 0);
}

TEST(resolution_entry_in_borderless_fullscreen_shows_the_desktop_size_without_a_native_label) {
    core::CharacterRom rom;
    if (!loadFont(rom)) return;
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    w.setMenuFont(rom);
    w.setDisplayMode(DisplayMode::Borderless);
    pump(60);
    const GameWindow::RenderInfo ri = w.renderInfo();
    PauseMenu::View view;
    view.displayMode = DisplayMode::Borderless;
    view.resolution = std::to_string(ri.displayW) + "X" + std::to_string(ri.displayH);   // what the window gives the menu in this mode
    PauseMenu m;
    m.show();
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Select);   // the graphics page
    std::vector<std::uint8_t> shown, withLabel;
    m.render(rom, view, shown);
    view.resolution = "NATIVE " + view.resolution;
    m.render(rom, view, withLabel);
    CHECK(shown != withLabel);   // the label is a visible difference: the window's text is the plain one (checked below through the real code path)
    // the real code path: Esc, Down, Enter, then the frame must equal the menu rendered with the plain text
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_DOWN, 1);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_DOWN, 1);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_RETURN, 1);
    CHECK(w.menuOpen());
    if (w.usesDirect3d()) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        const app::Viewport vp = app::computeViewport(cw, ch);
        view.resolution = std::to_string(ri.displayW) + "X" + std::to_string(ri.displayH);
        view.borders = w.borders();
        std::vector<std::uint8_t> want;
        m.render(rom, view, want);
        std::size_t bad = 0;
        for (int y = PauseMenu::kPanelY; y < PauseMenu::kPanelY + PauseMenu::kPanelH; ++y)
            for (int x = PauseMenu::kPanelX; x < PauseMenu::kPanelX + PauseMenu::kPanelW; ++x) {
                const std::uint32_t px = got[static_cast<std::size_t>(vp.y + y * vp.scale + vp.scale / 2) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(vp.x + x * vp.scale + vp.scale / 2)] & 0xFFFFFF;
                bad += (px == 0xFFFFFF) != (want[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] != 0);
            }
        std::printf("    graphics page in Borderless Fullscreen, panel pixels that differ from the plain-text menu: %zu\n", bad);
        CHECK(bad == 0);
    }
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    w.setDisplayMode(DisplayMode::Windowed);
}

// ---- TASK-034-6: Window Borders (title bar and frame of the windowed mode) ----
namespace {

RECT workAreaOf(HWND h) {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

bool hasCaption(HWND h) { return (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION; }

}  // namespace

TEST(window_borders_both_states_are_resizable_and_the_switch_needs_no_restart) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const HWND h = w.hwnd();
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(h, 1000, 700);
    pump(30);
    const auto hit = [&](int x, int y) { return static_cast<int>(SendMessageW(h, WM_NCHITTEST, 0, MAKELPARAM(static_cast<short>(x), static_cast<short>(y)))); };
    for (int round = 0; round < 3; ++round) {
        // frame on: the Windows frame, title bar, maximise button; Windows finds the resize edges itself
        CHECK(w.borders() && hasCaption(h));
        CHECK((GetWindowLongW(h, GWL_STYLE) & (WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU)) == (WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU));
        RECT wr{};
        GetWindowRect(h, &wr);
        CHECK(hit(wr.left + 1, (wr.top + wr.bottom) / 2) == HTLEFT && hit(wr.right - 2, wr.bottom - 2) == HTBOTTOMRIGHT && hit(wr.left + 100, wr.top + 10) == HTCAPTION);
        w.setBorders(false);   // no restart: the very same window
        pump(30);
        CHECK(!w.borders() && !hasCaption(h) && (GetWindowLongW(h, GWL_STYLE) & WS_THICKFRAME) != 0 && IsWindowVisible(h) != FALSE);
        GetWindowRect(h, &wr);
        CHECK(hit(wr.left + 1, (wr.top + wr.bottom) / 2) == HTLEFT && hit(wr.right - 2, wr.bottom - 2) == HTBOTTOMRIGHT && hit(wr.right - 2, wr.top + 1) == HTTOPRIGHT);   // the edges still resize it
        CHECK(clientSize(h).cx == 1000 && clientSize(h).cy == 700);
        if (w.usesDirect3d()) {
            std::vector<std::uint32_t> got;
            int cw = 0, ch = 0;
            CHECK(w.captureFrame(got, cw, ch));
            CHECK(cw == 1000 && ch == 700 && differences(got, expected(page, cw, ch)) == 0);
        }
        w.setBorders(true);
        pump(30);
    }
}

TEST(window_borders_a_maximised_window_stays_maximised_when_the_frame_is_switched) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const HWND h = w.hwnd();
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(h, 900, 600);
    pump(30);
    ShowWindow(h, SW_MAXIMIZE);
    pump(60);
    CHECK(IsZoomed(h) != FALSE);
    const RECT work = workAreaOf(h);
    w.setBorders(false);
    pump(60);
    CHECK(IsZoomed(h) != FALSE && !hasCaption(h));
    // a maximised window without frame is exactly the work area (no overhanging frame)
    CHECK(clientSize(h).cx == work.right - work.left && clientSize(h).cy == work.bottom - work.top);
    if (w.usesDirect3d()) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(cw == work.right - work.left && ch == work.bottom - work.top && differences(got, expected(page, cw, ch)) == 0);
    }
    w.setBorders(true);
    pump(60);
    CHECK(IsZoomed(h) != FALSE && hasCaption(h) && clientSize(h).cx <= work.right - work.left && clientSize(h).cy < work.bottom - work.top);
    ShowWindow(h, SW_RESTORE);   // restoring gives the normal window back (not a window the size of the screen)
    pump(60);
    CHECK(!IsZoomed(h) && clientSize(h).cx == 900 && clientSize(h).cy == 600);
}

TEST(window_borders_switching_the_frame_on_never_leaves_the_window_larger_than_the_screen) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    const HWND h = w.hwnd();
    const hires::Page page = busyPage();
    w.setPage(page);
    w.setBorders(false);
    pump(30);
    const RECT work = workAreaOf(h);
    SetWindowPos(h, nullptr, work.left, work.top, work.right - work.left, work.bottom - work.top, SWP_NOZORDER | SWP_NOACTIVATE);   // a bare window as big as the work area
    pump(40);
    CHECK(clientSize(h).cx == work.right - work.left && clientSize(h).cy == work.bottom - work.top);
    w.setBorders(true);
    pump(40);
    RECT wr{};
    GetWindowRect(h, &wr);
    CHECK(hasCaption(h));
    CHECK(wr.left >= work.left && wr.top >= work.top && wr.right <= work.right && wr.bottom <= work.bottom);   // the picture area gave way, the window is all on the monitor
    CHECK(clientSize(h).cx >= 140 && clientSize(h).cy >= 96 && clientSize(h).cx < work.right - work.left);
    if (w.usesDirect3d()) {
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(got, cw, ch));
        CHECK(cw == clientSize(h).cx && ch == clientSize(h).cy && differences(got, expected(page, cw, ch)) == 0);
    }
    // a window pushed against the right/bottom edge: the frame does not push it off the screen
    w.setBorders(false);
    pump(30);
    setClient(h, 800, 500);
    SetWindowPos(h, nullptr, work.right - 800, work.bottom - 500, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(30);
    w.setBorders(true);
    pump(30);
    GetWindowRect(h, &wr);
    CHECK(wr.right <= work.right && wr.bottom <= work.bottom && wr.left >= work.left && wr.top >= work.top);
}

TEST(window_borders_apply_to_windowed_mode_only_and_the_menu_says_so) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    // the menu's note: only on the Window Borders entry, only while Borderless Fullscreen is active
    if (haveFont) {
        PauseMenu m;
        m.show();
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Select);
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Down);   // Window Borders
        PauseMenu::View windowed, borderless;
        windowed.displayMode = DisplayMode::Windowed;
        borderless.displayMode = DisplayMode::Borderless;
        std::vector<std::uint8_t> a, b, c;
        const auto rowsThatDiffer = [](const std::vector<std::uint8_t>& p, const std::vector<std::uint8_t>& q) {
            std::vector<int> rows;
            for (int y = 0; y < 192; ++y) {
                bool differs = false;
                for (int x = 0; x < 280; ++x) differs |= p[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] != q[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)];
                if (differs) rows.push_back(y);
            }
            return rows;
        };
        m.render(rom, windowed, a);
        m.render(rom, borderless, b);
        // the two views differ in the Display Mode entry (text row 8) and, with Window Borders selected, in the note (text row 17); nowhere else
        int inEntry = 0, inNote = 0, elsewhere = 0;
        for (int y : rowsThatDiffer(a, b)) (y >= 8 * 8 && y < 9 * 8 ? inEntry : y >= 17 * 8 && y < 18 * 8 ? inNote : elsewhere)++;
        CHECK(inEntry > 0 && inNote > 0 && elsewhere == 0);
        m.key(PauseMenu::Key::Up);   // Resolution selected: no note any more
        m.render(rom, windowed, a);
        m.render(rom, borderless, c);
        inEntry = inNote = elsewhere = 0;
        for (int y : rowsThatDiffer(a, c)) (y >= 8 * 8 && y < 9 * 8 ? inEntry : y >= 17 * 8 && y < 18 * 8 ? inNote : elsewhere)++;
        CHECK(inEntry > 0 && inNote == 0 && elsewhere == 0);
    }
    // in Borderless Fullscreen the entry changes the setting, the window does not change, and the frame is there when the window comes back
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    setClient(w.hwnd(), 1000, 700);
    pump(30);
    w.setDisplayMode(DisplayMode::Borderless);
    pump(60);
    const SIZE full = clientSize(w.hwnd());
    w.setBorders(false);
    pump(30);
    CHECK(!w.borders() && w.fullscreen() && clientSize(w.hwnd()).cx == full.cx && clientSize(w.hwnd()).cy == full.cy);
    w.setDisplayMode(DisplayMode::Windowed);
    pump(60);
    CHECK(!hasCaption(w.hwnd()) && clientSize(w.hwnd()).cx == 1000 && clientSize(w.hwnd()).cy == 700);
    w.setBorders(true);
    pump(30);
    CHECK(hasCaption(w.hwnd()) && clientSize(w.hwnd()).cx == 1000 && clientSize(w.hwnd()).cy == 700);
}

TEST(window_borders_switching_changes_nothing_in_the_game_or_its_clock) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int changes = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        while (!done) {
            if (disturb) {
                w.setBorders(!w.borders());
                ++res.changes;
            }
            pump(5);
        }
        worker.join();
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks; %d frame switches while it ran; page equal %d\n", kTicks, disturbed.changes, plain.page == disturbed.page);
    CHECK(disturbed.changes >= 6);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int changes = 0;
    while (!done) {
        w.setBorders(!w.borders());
        ++changes;
        pump(15);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d frame switches in 0.8 s; cycles handed out %lld, exact %lld, skipped %lld\n", changes, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(changes >= 10);
    CHECK(handed == exact && clock.skipped() == 0);
}

TEST(window_borders_setting_is_saved_at_once_and_restored_with_the_window) {
    const auto dir = scratchDir("borders");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, start);
        setClient(w.hwnd(), 1000, 700);
        pump(30);
        w.setBorders(false);
        CHECK(!store.load().windowBorders);   // written at the change, not only at the exit
        w.setBorders(true);
        CHECK(store.load().windowBorders);
        w.setBorders(false);
    }
    const Settings kept = store.load();
    CHECK(!kept.windowBorders && kept.hasWindowRect && kept.windowW == 1000 && kept.windowH == 700);
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, kept);
        pump(40);
        CHECK(!w.borders() && !hasCaption(w.hwnd()) && IsWindowVisible(w.hwnd()) != FALSE);   // the frame is off from the first moment
        CHECK(clientSize(w.hwnd()).cx == 1000 && clientSize(w.hwnd()).cy == 700);
        w.handleHotkey(VK_F8, false, false);   // F8 still switches it
        pump(30);
        CHECK(w.borders() && hasCaption(w.hwnd()) && store.load().windowBorders);
    }
    std::filesystem::remove_all(dir);
}

// ---- TASK-034-7: Background (Black, Ambient Glow) ----
#include "../src/app/background.h"
#include "../src/app/glow.h"

namespace {

std::vector<std::uint32_t> solidPicture(std::uint32_t argb) {   // on the heap: 215 KB each
    return std::vector<std::uint32_t>(280 * 192, argb);
}

int peakOf(std::uint32_t argb) { return static_cast<int>(std::max({(argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF})); }
int redOf(std::uint32_t argb) { return static_cast<int>((argb >> 16) & 0xFF); }
int greenOf(std::uint32_t argb) { return static_cast<int>((argb >> 8) & 0xFF); }
int blueOf(std::uint32_t argb) { return static_cast<int>(argb & 0xFF); }

std::uint32_t at(const std::vector<std::uint32_t>& frame, int cw, int x, int y) { return frame[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF; }

// the picture area of a captured frame equals the expected picture (the background must never reach into it)
std::size_t insideDiffers(const std::vector<std::uint32_t>& got, const hires::Page& page, int cw, int ch) {
    const std::vector<unsigned> want = expected(page, cw, ch);
    const app::Viewport vp = app::computeViewport(cw, ch);
    std::size_t bad = 0;
    for (int y = vp.y; y < vp.y + vp.h; ++y)
        for (int x = vp.x; x < vp.x + vp.w; ++x) bad += at(got, cw, x, y) != want[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)];
    return bad;
}

hires::Page allWhitePage() {
    hires::Page p;
    p.clear(0x7F);   // every pixel lit: a white picture
    return p;
}

}  // namespace

// The picture area of a captured frame equals this 280 x 192 image drawn at the frame's scale.
static std::size_t insideDiffersFromImage(const std::vector<std::uint32_t>& got, const std::vector<std::uint32_t>& image, int cw, int ch) {
    const app::Viewport vp = app::computeViewport(cw, ch);
    std::size_t bad = 0;
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) bad += at(got, cw, vp.x + x, vp.y + y) != (image[static_cast<std::size_t>(y / vp.scale) * 280 + static_cast<std::size_t>(x / vp.scale)] & 0xFFFFFF);
    return bad;
}

TEST(glow_field_backdrop_is_the_blurred_picture_black_stays_black_hue_and_mass_are_kept) {
    app::GlowField g;
    float r, gr, b;
    const auto black = solidPicture(0xFF000000);
    g.update(black.data(), 1.0, 4);
    for (int y = 0; y < 192; y += 17)
        for (int x = 0; x < 280; x += 13) {
            g.backdrop(x, y, r, gr, b);
            CHECK(r == 0.0f && gr == 0.0f && b == 0.0f);   // nothing in the picture, nothing behind it
        }
    CHECK(g.backdropBytes()[3] == 255);
    // a solid colour stays that colour whatever the blur (the blur extends the picture's own edges)
    const auto green = solidPicture(0xFF00FF00);
    g.reset();
    g.update(green.data(), 0.0, 9);
    g.backdrop(0, 0, r, gr, b);
    CHECK(std::abs(r) < 1e-4f && std::abs(gr - 1.0f) < 1e-4f && std::abs(b) < 1e-4f);
    g.backdrop(140, 96, r, gr, b);
    CHECK(std::abs(r) < 1e-4f && std::abs(gr - 1.0f) < 1e-4f && std::abs(b) < 1e-4f);
    // a white patch: without blur it is exactly the patch; with blur it spreads, gets fainter, and keeps its total brightness
    auto patch = solidPicture(0xFF000000);
    for (int y = 90; y < 102; ++y)
        for (int x = 134; x < 146; ++x) patch[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFF;
    g.reset();
    g.update(patch.data(), 0.0, 0);
    g.backdrop(140, 96, r, gr, b);
    CHECK(r == 1.0f);
    g.backdrop(140, 110, r, gr, b);
    CHECK(r == 0.0f);   // 8 pixels below the patch: nothing without blur
    double sharp = 0;
    for (int y = 0; y < 192; ++y)
        for (int x = 0; x < 280; ++x) {
            g.backdrop(x, y, r, gr, b);
            sharp += r;
        }
    g.reset();
    g.update(patch.data(), 0.0, 6);
    double soft = 0;
    float centre = 0;
    for (int y = 0; y < 192; ++y)
        for (int x = 0; x < 280; ++x) {
            g.backdrop(x, y, r, gr, b);
            soft += r;
            if (x == 140 && y == 96) centre = r;
        }
    g.backdrop(140, 110, r, gr, b);
    std::printf("    a 12 x 12 patch, blur radius 6: centre %.2f, 14 px below it %.3f, total brightness %.1f -> %.1f\n", centre, r, sharp, soft);
    CHECK(centre < 0.6f && centre > 0.05f && r > 0.001f);   // fainter, and spread beyond the patch
    CHECK(std::abs(soft - sharp) < 0.01 * sharp);           // nothing lost or gained
    // the first picture is taken as it is; reset starts again
    g.reset();
    g.update(green.data(), 0.0, 0);
    g.backdrop(5, 5, r, gr, b);
    CHECK(gr == 1.0f);
}

TEST(glow_field_follows_the_game_within_a_few_frames_so_movement_shows) {
    app::GlowField g;
    float r, gr, b;
    const auto white = solidPicture(0xFFFFFFFF), black = solidPicture(0xFF000000);
    g.update(black.data(), 0.0, 0);
    for (int frame = 0; frame < 3; ++frame) g.update(white.data(), 1.0 / 60.0, 0);   // three frames at 60 per second
    g.backdrop(100, 100, r, gr, b);
    std::printf("    black -> white: after 3 frames the backdrop is at %.2f\n", r);
    CHECK(r > 0.5f && r < 0.65f);
    for (int frame = 0; frame < 15; ++frame) g.update(white.data(), 1.0 / 60.0, 0);
    g.backdrop(100, 100, r, gr, b);
    CHECK(r > 0.97f);                                                            // a quarter of a second: all the way
    g.update(black.data(), 0.06, 0);                                             // one time constant back down: 37 %
    g.backdrop(100, 100, r, gr, b);
    CHECK(r > 0.34f && r < 0.40f);
    g.update(black.data(), 0.0, 0);                                              // no time, no change
    float r2;
    g.backdrop(100, 100, r2, gr, b);
    CHECK(r2 == r);
    // a block that moves from the left to the right: the backdrop follows it
    const auto blockAt = [](int x0) {
        auto pic = solidPicture(0xFF000000);
        for (int y = 82; y < 110; ++y)
            for (int x = x0; x < x0 + 28; ++x) pic[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFF;
        return pic;
    };
    app::GlowField m;
    m.update(blockAt(30).data(), 0.0, 3);
    for (int frame = 0; frame < 6; ++frame) m.update(blockAt(220).data(), 1.0 / 60.0, 3);   // jumps to the right and stays: 6 frames
    float left, right;
    m.backdrop(44, 96, left, gr, b);
    m.backdrop(234, 96, right, gr, b);
    std::printf("    a block that jumped from the left to the right: after 6 frames left %.2f, right %.2f\n", left, right);
    CHECK(right > 0.7f && left < 0.3f);
}

TEST(glow_field_edge_colours_follow_the_picture_at_once_are_smoothed_along_the_edge_and_cover_all_four_sides) {
    app::GlowField g;
    const auto bgra = [&](int row, int i, int& r, int& gr, int& b) {
        const std::uint8_t* px = &g.edgeBytes()[(static_cast<std::size_t>(row) * app::kEdgeW + static_cast<std::size_t>(i)) * 4];
        b = px[0];
        gr = px[1];
        r = px[2];
    };
    int r, gr, b;
    // a solid colour: every edge texel is that colour (top, bottom: 280; left, right: 192)
    const auto red = solidPicture(0xFFFF0000);
    g.update(red.data(), 1.0, 3);
    g.updateEdges(red.data());
    for (int row = 0; row < 4; ++row)
        for (int i = 0; i < (row < 2 ? 280 : 192); i += 13) {
            bgra(row, i, r, gr, b);
            CHECK(r == 255 && gr == 0 && b == 0);
        }
    // the edges follow the picture immediately (the backdrop is slower): black frame after 1 ms
    const auto black = solidPicture(0xFF000000);
    g.update(black.data(), 0.001, 3);
    g.updateEdges(black.data());
    bgra(0, 100, r, gr, b);
    CHECK(r == 0 && gr == 0 && b == 0);
    // four different sides: top red, bottom green, left blue, right white (the outer three pixels)
    auto sides = solidPicture(0xFF000000);
    for (int d = 0; d < 3; ++d)
        for (int x = 0; x < 280; ++x) {
            sides[static_cast<std::size_t>(d) * 280 + static_cast<std::size_t>(x)] = 0xFFFF0000;
            sides[static_cast<std::size_t>(191 - d) * 280 + static_cast<std::size_t>(x)] = 0xFF00FF00;
        }
    for (int d = 0; d < 3; ++d)
        for (int y = 20; y < 172; ++y) {
            sides[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(d)] = 0xFF0000FF;
            sides[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(279 - d)] = 0xFFFFFFFF;
        }
    g.updateEdges(sides.data());
    bgra(0, 140, r, gr, b);
    CHECK(r == 255 && gr == 0 && b == 0);
    bgra(1, 140, r, gr, b);
    CHECK(r == 0 && gr == 255 && b == 0);
    bgra(2, 96, r, gr, b);
    CHECK(r == 0 && gr == 0 && b == 255);
    bgra(3, 96, r, gr, b);
    CHECK(r == 255 && gr == 255 && b == 255);
    // one bright pixel is spread over the 11 texels around it and weakened to a thirty-third; nothing beyond them
    auto speck = solidPicture(0xFF000000);
    speck[static_cast<std::size_t>(0) * 280 + 140] = 0xFFFFFFFF;   // top edge, x = 140
    g.updateEdges(speck.data());
    int lit = 0, peakValue = 0;
    for (int i = 0; i < 280; ++i) {
        bgra(0, i, r, gr, b);
        if (r) {
            ++lit;
            peakValue = std::max(peakValue, r);
            CHECK(i >= 135 && i <= 145);
        }
    }
    CHECK(lit == 11 && peakValue >= 6 && peakValue <= 9);   // 255 / 33 = 7.7
}

TEST(ambient_glow_in_the_window_is_seamless_at_the_edge_shows_shapes_and_movement_and_stays_faint) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    const hires::Page white = allWhitePage();
    w.setPage(white);
    setClient(w.hwnd(), 1920, 1080);   // a picture 1400 x 960 at (260, 60): bars on every side
    pump(40);
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    // Black: the bars are exactly black
    w.setBackground(app::Background::Black);
    CHECK(w.captureFrame(got, cw, ch) && cw == 1920 && ch == 1080);
    const app::Viewport vp = app::computeViewport(cw, ch);
    std::size_t lit = 0;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x)
            if (!(x >= vp.x && x < vp.x + vp.w && y >= vp.y && y < vp.y + vp.h)) lit += at(got, cw, x, y) != 0;
    CHECK(lit == 0 && insideDiffers(got, white, cw, ch) == 0);
    // Ambient Glow next to a picture that is white right to its edge: no step, then a faint backdrop that only ever fades
    w.setBackground(app::Background::AmbientGlow);
    CHECK(w.captureFrame(got, cw, ch));
    CHECK(insideDiffers(got, white, cw, ch) == 0);   // no bloom into the game graphics
    const int midY = vp.y + vp.h / 2;
    const int next = peakOf(at(got, cw, vp.x - 1, midY)), inside = peakOf(at(got, cw, vp.x, midY));
    const int d30 = peakOf(at(got, cw, vp.x - 30, midY)), d130 = peakOf(at(got, cw, vp.x - 130, midY)), screenEdge = peakOf(at(got, cw, 0, midY)), corner = peakOf(at(got, cw, 0, 0));
    std::printf("    white-edged picture: picture edge %d, bar beside it %d, 30 px out %d, 130 px out %d, screen edge %d, far corner %d (of 255)\n", inside, next, d30, d130, screenEdge, corner);
    CHECK(inside == 255 && next >= 245);   // seamless: the bar next to the picture is the picture's own colour
    CHECK(d30 < next && d130 < d30 && screenEdge <= d130);
    CHECK(d130 >= 18 && d130 <= 45);       // faint, far in the background (at most 15 % of a colour)
    CHECK(screenEdge >= 12 && screenEdge <= 38 && corner <= 38);
    int worstRise = 0;
    for (int x = vp.x - 1; x > 0; --x) worstRise = std::max(worstRise, peakOf(at(got, cw, x - 1, midY)) - peakOf(at(got, cw, x, midY)));
    CHECK(worstRise <= 1);   // it only ever fades outwards (a level of noise hides the steps)
    // all round the picture: no step on any side or corner (solid green picture, so the edge colour is green everywhere)
    std::vector<std::uint32_t> green(280 * 192, 0xFF00FF00u), black(280 * 192, 0xFF000000u);
    w.setImage(green);
    CHECK(w.captureFrame(got, cw, ch));
    int seam = 255;
    for (int x = vp.x - 1; x <= vp.x + vp.w; ++x) {
        seam = std::min(seam, greenOf(at(got, cw, x, vp.y - 1)));
        seam = std::min(seam, greenOf(at(got, cw, x, vp.y + vp.h)));
    }
    for (int y = vp.y - 1; y <= vp.y + vp.h; ++y) {
        seam = std::min(seam, greenOf(at(got, cw, vp.x - 1, y)));
        seam = std::min(seam, greenOf(at(got, cw, vp.x + vp.w, y)));
    }
    std::printf("    green picture: the weakest green of the ring of bar pixels touching the picture: %d (of 255)\n", seam);
    CHECK(seam >= 240);
    CHECK(redOf(at(got, cw, vp.x - 1, midY)) <= 4 && blueOf(at(got, cw, vp.x - 1, midY)) <= 4);   // and the hue is the picture's
    // a black-edged picture (the game's own look: a black border, the maze inside): the bars start black at its edge and rise into a soft halo that then fades
    std::vector<std::uint32_t> framed(280 * 192, 0xFF000000u);
    for (int y = 12; y < 180; ++y)
        for (int x = 12; x < 268; ++x) framed[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFFu;
    w.setImage(framed);
    CHECK(w.captureFrame(got, cw, ch));
    CHECK(insideDiffersFromImage(got, framed, cw, ch) == 0);
    int values[240];
    int peak = 0, peakAt = 0;
    for (int d = 1; d <= 240; ++d) {
        values[d - 1] = peakOf(at(got, cw, vp.x - d, midY));
        if (values[d - 1] > peak) {
            peak = values[d - 1];
            peakAt = d;
        }
    }
    std::printf("    black-edged picture: bar beside it %d, halo peak %d at %d px out, 240 px out %d\n", values[0], peak, peakAt, values[239]);
    CHECK(values[0] <= 4);                                         // no step against the black border
    CHECK(peak >= values[0] + 8 && peakAt >= 15 && peakAt <= 150);   // a soft halo a little way out ...
    CHECK(values[239] < peak && peak <= 40);                       // ... that then fades, faint
    // a single bright pixel on the picture's edge does not streak outwards
    std::vector<std::uint32_t> speck(280 * 192, 0xFF000000u);
    speck[static_cast<std::size_t>(96) * 280] = 0xFFFFFFFFu;
    w.setImage(speck);
    CHECK(w.captureFrame(got, cw, ch));
    const int speckMid = (96 * vp.scale) + vp.scale / 2;
    int streak = 0;
    for (int d = 1; d <= 60; ++d) streak = std::max(streak, peakOf(at(got, cw, vp.x - d, vp.y + speckMid)));
    std::printf("    one white pixel on the picture's edge: the strongest bar pixel in line with it: %d (of 255)\n", streak);
    CHECK(streak <= 12);
    // a picture with different colours at its two sides: each side takes its own
    std::vector<std::uint32_t> halves(280 * 192, 0xFF0000FFu);
    for (int y = 0; y < 192; ++y)
        for (int x = 0; x < 140; ++x) halves[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFF0000u;
    w.setImage(halves);
    CHECK(w.captureFrame(got, cw, ch));
    const std::uint32_t left = at(got, cw, vp.x - 1, midY), right = at(got, cw, vp.x + vp.w, midY);
    CHECK(redOf(left) >= 240 && blueOf(left) <= 4 && blueOf(right) >= 240 && redOf(right) <= 4);
    // no content, no glow
    w.setImage(black);
    CHECK(w.captureFrame(got, cw, ch));
    int brightest = 0;
    for (int x = 0; x < vp.x; x += 7) brightest = std::max(brightest, peakOf(at(got, cw, x, midY)));
    CHECK(brightest <= 1);
    // SHAPES: two white bands (full width) with black between them: the bars show both bands as soft shapes with a dark gap between them
    std::vector<std::uint32_t> bands(280 * 192, 0xFF000000u);
    for (int y = 30; y < 60; ++y)
        for (int x = 0; x < 280; ++x) bands[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFFu;
    for (int y = 130; y < 160; ++y)
        for (int x = 0; x < 280; ++x) bands[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFFu;
    w.setImage(bands);
    CHECK(w.captureFrame(got, cw, ch));
    const double zoom = app::GlowField::kBackdropScale * vp.scale;   // the backdrop: the picture repeated outwards at 0.8 of its own scale
    const auto screenY = [&](int gameY) { return static_cast<int>(vp.y + vp.h / 2 + (gameY - 96) * zoom); };
    const int colX = vp.x - 120;
    const int upper = peakOf(at(got, cw, colX, screenY(45))), lower = peakOf(at(got, cw, colX, screenY(145))), gap = peakOf(at(got, cw, colX, screenY(96)));
    std::printf("    two white bands behind the picture: upper %d, lower %d, the gap between them %d (of 255)\n", upper, lower, gap);
    CHECK(upper >= 20 && lower >= 20 && gap * 3 <= std::min(upper, lower));   // both shapes show, the gap is dark
    // MOVEMENT: a block on the left of the picture, then the same block on the right: the left bar, then the right bar, lights up
    const auto blockPicture = [](int x0) {
        std::vector<std::uint32_t> pic(280 * 192, 0xFF000000u);
        for (int y = 82; y < 110; ++y)
            for (int x = x0; x < x0 + 28; ++x) pic[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFFu;
        return pic;
    };
    const auto barLight = [&](bool leftSide) {
        long sum = 0;
        for (int y = midY - 100; y < midY + 100; y += 5)
            for (int x = leftSide ? 20 : vp.x + vp.w + 20; x < (leftSide ? vp.x - 20 : cw - 20); x += 5) sum += peakOf(at(got, cw, x, y));
        return sum;
    };
    w.setImage(blockPicture(30));
    CHECK(w.captureFrame(got, cw, ch));
    const long leftWhenLeft = barLight(true), rightWhenLeft = barLight(false);
    w.setImage(blockPicture(220));
    CHECK(w.captureFrame(got, cw, ch));
    const long leftWhenRight = barLight(true), rightWhenRight = barLight(false);
    std::printf("    a block on the left of the picture: left bar %ld, right bar %ld; on the right: left bar %ld, right bar %ld\n", leftWhenLeft, rightWhenLeft, leftWhenRight, rightWhenRight);
    CHECK(leftWhenLeft > 3 * rightWhenLeft && rightWhenRight > 3 * leftWhenRight && leftWhenLeft > 500 && rightWhenRight > 500);
    // the picture area is still the game's whatever the window shape
    w.setPage(white);
    for (const SIZE& s : {SIZE{1000, 700}, SIZE{1280, 720}, SIZE{2560 / 2, 1100}, SIZE{900, 900}}) {
        setClient(w.hwnd(), s.cx, s.cy);
        pump(20);
        CHECK(w.captureFrame(got, cw, ch) && cw == s.cx && ch == s.cy);
        CHECK(insideDiffers(got, white, cw, ch) == 0);
    }
}

TEST(ambient_glow_is_not_changed_by_the_pause_menu_and_follows_the_game_not_the_menu) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    if (haveFont) w.setMenuFont(rom);
    w.setPage(allWhitePage());
    setClient(w.hwnd(), 1920, 1080);
    pump(40);
    w.setBackground(app::Background::AmbientGlow);
    std::vector<std::uint32_t> closed, open;
    int cw = 0, ch = 0;
    CHECK(w.captureFrame(closed, cw, ch));
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen());
    CHECK(w.captureFrame(open, cw, ch));
    const app::Viewport vp = app::computeViewport(cw, ch);
    std::size_t differing = 0;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x)
            if (!(x >= vp.x && x < vp.x + vp.w && y >= vp.y && y < vp.y + vp.h)) differing += at(closed, cw, x, y) != at(open, cw, x, y);
    CHECK(differing == 0);   // the dimmed picture and the menu do not change the bars
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
}

TEST(background_is_changed_from_the_pause_menu_kept_in_the_settings_and_restored) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    const auto dir = scratchDir("background");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        if (haveFont) w.setMenuFont(rom);
        w.attachSettings(&store, start);
        CHECK(w.background() == app::Background::Black);
        const HWND h = w.hwnd();
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Graphics Settings
        for (int i = 0; i < 4; ++i) SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);   // Background
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);
        CHECK(w.background() == app::Background::AmbientGlow && w.menuOpen());
        CHECK(store.load().background == app::Background::AmbientGlow);   // written at once
        SendMessageW(h, WM_KEYDOWN, VK_LEFT, 1);
        CHECK(w.background() == app::Background::Black && store.load().background == app::Background::Black);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Enter = next
        CHECK(w.background() == app::Background::AmbientGlow);
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(3).x, graphicsItem(3).y));   // a click: next (the CRT bezel; its frame moves the picture)
        CHECK(w.background() == app::Background::CrtBezel);
        const auto clickNow = [&]() {
            const app::Viewport v = w.renderInfo().viewport;
            SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(static_cast<short>(v.x + graphicsItem(3).x * v.w / 280), static_cast<short>(v.y + graphicsItem(3).y * v.h / 192)));
        };
        clickNow();
        CHECK(w.background() == app::Background::Desktop);
        clickNow();
        CHECK(w.background() == app::Background::Black);
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);   // the entry is still selected: Right = next
        CHECK(w.background() == app::Background::AmbientGlow);
    }
    CHECK(store.load().background == app::Background::AmbientGlow);
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, store.load());
        CHECK(w.background() == app::Background::AmbientGlow);   // the next start
    }
    std::filesystem::remove_all(dir);
}

TEST(background_menu_entry_shows_the_choice) {
    core::CharacterRom rom;
    if (!loadFont(rom)) return;
    PauseMenu m;
    m.show();
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Select);
    PauseMenu::View black, glow;
    glow.background = app::Background::AmbientGlow;
    std::vector<std::uint8_t> a, b;
    m.render(rom, black, a);
    m.render(rom, glow, b);
    int rowsDiffering = 0, elsewhere = 0;
    for (int y = 0; y < 192; ++y) {
        bool differs = false;
        for (int x = 0; x < 280; ++x) differs |= a[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] != b[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)];
        if (differs) {
            ++rowsDiffering;
            if (y < 11 * 8 || y >= 12 * 8) ++elsewhere;   // the Background entry is text row 11
        }
    }
    CHECK(rowsDiffering > 0 && elsewhere == 0);
}

TEST(background_changes_while_the_game_runs_leave_the_game_and_its_clock_untouched) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int changes = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        w.setBackground(app::Background::AmbientGlow);
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        while (!done) {
            if (disturb) {
                w.cycleBackground(1);
                ++res.changes;
            }
            pump(5);
        }
        worker.join();
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks, glow drawn all the time; %d background changes while it ran; page equal %d\n", kTicks, disturbed.changes, plain.page == disturbed.page);
    CHECK(disturbed.changes >= 6);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    w.setBackground(app::Background::AmbientGlow);
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int changes = 0;
    while (!done) {
        w.cycleBackground(1);
        ++changes;
        pump(15);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d background changes in 0.8 s; cycles handed out %lld, exact %lld, skipped %lld\n", changes, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(changes >= 10);
    CHECK(handed == exact && clock.skipped() == 0);
}

// ---- TASK-034-7: the framed backgrounds: Apple II CRT monitor bezel and Apple II desktop, drawn in code ----
#include <chrono>

#include "../src/app/background_art.h"
#include "../src/app/framed_layout.h"

namespace {

using app::Background;

bool nearColour(std::uint32_t argb, float r, float g, float b, float tol) {
    const float pr = static_cast<float>((argb >> 16) & 0xFF) / 255.0f, pg = static_cast<float>((argb >> 8) & 0xFF) / 255.0f, pb = static_cast<float>(argb & 0xFF) / 255.0f;
    return std::fabs(pr - r) <= tol && std::fabs(pg - g) <= tol && std::fabs(pb - b) <= tol;
}

float lumOf(std::uint32_t argb) { return (0.30f * static_cast<float>((argb >> 16) & 0xFF) + 0.59f * static_cast<float>((argb >> 8) & 0xFF) + 0.11f * static_cast<float>(argb & 0xFF)) / 255.0f; }

// the plastic of the bezel: light, warm (red above blue)
bool isPlastic(std::uint32_t argb) {
    const int r = static_cast<int>((argb >> 16) & 0xFF), b = static_cast<int>(argb & 0xFF);
    return lumOf(argb) > 0.45f && r > b + 8;
}

struct Art {
    int w = 0, h = 0;
    app::Viewport vp;
    std::vector<std::uint32_t> px;
    std::uint32_t at(int x, int y) const { return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)]; }
};

Art makeArt(Background kind, int w, int h, const core::CharacterRom* font) {
    Art a;
    a.w = w;
    a.h = h;
    a.vp = app::computeViewportFor(kind, w, h);
    app::ArtInput in;
    in.kind = kind;
    in.width = w;
    in.height = h;
    in.viewport = a.vp;
    in.font = font;
    CHECK(app::renderBackgroundArt(in, a.px));
    return a;
}

// The extents of the plastic housing along the middle row and middle column of the picture.
struct Extents { int left = -1, right = -1, top = -1, bottom = -1; };
Extents housingExtents(const Art& a) {
    Extents e;
    const int cy = a.vp.y + a.vp.h / 2, cx = a.vp.x + a.vp.w / 2;
    for (int x = 0; x < a.w; ++x)
        if (isPlastic(a.at(x, cy))) { e.left = x; break; }
    for (int x = a.w - 1; x >= 0; --x)
        if (isPlastic(a.at(x, cy))) { e.right = x; break; }
    for (int y = 0; y < a.h; ++y)
        if (isPlastic(a.at(cx, y))) { e.top = y; break; }
    for (int y = a.h - 1; y >= 0; --y)
        if (isPlastic(a.at(cx, y))) { e.bottom = y; break; }
    return e;
}

}  // namespace

TEST(framed_layout_the_picture_is_the_largest_whole_scale_that_leaves_room_for_the_frame) {
    CHECK(app::computeViewportFor(Background::Black, 1920, 1080).scale == 5 && app::computeViewportFor(Background::AmbientGlow, 1920, 1080).scale == 5);   // unframed: as before
    const SIZE sizes[] = {{1920, 1080}, {1280, 720}, {2560, 1080}, {3440, 1440}, {5120, 1440}, {1024, 768}, {1920, 1200}, {2560, 1440}, {3840, 2160}, {900, 900}, {1000, 1700}};
    for (Background kind : {Background::CrtBezel, Background::Desktop}) {
        const app::FrameUnits u = app::frameUnits(kind);
        for (const SIZE& s : sizes) {
            const app::Viewport v = app::computeViewportFor(kind, s.cx, s.cy);
            CHECK(v.scale >= 1 && v.w == 280 * v.scale && v.h == 192 * v.scale);
            // the whole frame fits at this scale ...
            CHECK(v.x - u.left * v.scale >= 0 && v.y - u.top * v.scale >= 0 && v.x + v.w + u.right * v.scale <= s.cx && v.y + v.h + u.bottom * v.scale <= s.cy);
            // ... and would not at the next one
            const int n = v.scale + 1;
            CHECK((280 + u.left + u.right) * n > s.cx || (192 + u.top + u.bottom) * n > s.cy);
            // the frame is centred in the window (the picture sits inside it by the frame's own sizes)
            const int frameLeft = v.x - u.left * v.scale, frameRight = s.cx - (v.x + v.w + u.right * v.scale);
            const int frameTop = v.y - u.top * v.scale, frameBottom = s.cy - (v.y + v.h + u.bottom * v.scale);
            CHECK(std::abs(frameLeft - frameRight) <= 1 && std::abs(frameTop - frameBottom) <= 1);
        }
        const app::Viewport tiny = app::computeViewportFor(kind, 200, 140);   // too small for any frame: the picture is shrunk as without one, never invisible
        CHECK(tiny.scale == 0 && !tiny.empty() && tiny.w <= 200 && tiny.h <= 140);
    }
    // the bezel's housing is a fixed shape: the same pixels at the same scale however wide or tall the window is
    CHECK(app::computeViewportFor(Background::CrtBezel, 1920, 1080).scale == 4 && app::computeViewportFor(Background::CrtBezel, 2560, 1080).scale == 4 && app::computeViewportFor(Background::CrtBezel, 5120, 1080).scale == 4);
}

TEST(background_names_cycle_and_the_settings_file_keeps_the_choice_all_four) {
    CHECK(app::kBackgroundCount == 4);
    const Background all[4] = {Background::Black, Background::AmbientGlow, Background::CrtBezel, Background::Desktop};
    const char* keys[4] = {"black", "glow", "bezel", "desktop"};
    const char* labels[4] = {"BLACK", "AMBIENT GLOW", "APPLE II CRT BEZEL", "APPLE II DESKTOP"};
    for (int i = 0; i < 4; ++i) {
        CHECK(std::string(app::backgroundKey(all[i])) == keys[i] && std::string(app::backgroundLabel(all[i])) == labels[i]);
        CHECK(app::nextBackground(all[i], 1) == all[(i + 1) % 4] && app::nextBackground(all[i], -1) == all[(i + 3) % 4]);
        Background b = Background::Black;
        CHECK(app::parseBackground(keys[i], b) && b == all[i]);
        Settings s;
        s.background = all[i];
        CHECK(SettingsStore::parse(SettingsStore::format(s)).background == all[i]);
    }
    Background b = Background::Desktop;
    CHECK(!app::parseBackground("rainbow", b) && b == Background::Desktop);
    CHECK(SettingsStore::parse("background=sideways\n").background == Background::Black);
    CHECK(app::hasFrame(Background::CrtBezel) && app::hasFrame(Background::Desktop) && !app::hasFrame(Background::Black) && !app::hasFrame(Background::AmbientGlow));
}

TEST(crt_bezel_art_is_a_43_glass_in_a_fixed_shape_housing_that_never_stretches_with_the_window) {
    core::CharacterRom rom;
    const Art a = makeArt(Background::CrtBezel, 1920, 1080, nullptr);
    const int S = a.vp.scale;
    CHECK(S == 4);
    const int cx = a.vp.x + a.vp.w / 2, cy = a.vp.y + a.vp.h / 2;
    // the glass: black, 4:3, centred on the picture. Scan out from the picture's centre until something that is not black.
    const auto edgeOfBlack = [&](int dx, int dy) {
        int x = cx, y = cy, n = 0;
        while (x >= 0 && y >= 0 && x < a.w && y < a.h && lumOf(a.at(x, y)) < 0.05f) { x += dx; y += dy; ++n; }
        return n;
    };
    const int gl = edgeOfBlack(-1, 0), gr = edgeOfBlack(1, 0), gt = edgeOfBlack(0, -1), gb = edgeOfBlack(0, 1);
    const double ratio = static_cast<double>(gl + gr) / (gt + gb);
    std::printf("    glass %d x %d pixels, ratio %.3f (4:3 = 1.333); picture %d x %d inside it\n", gl + gr, gt + gb, ratio, a.vp.w, a.vp.h);
    CHECK(std::fabs(ratio - 4.0 / 3.0) < 0.012);
    CHECK(gl + gr > a.vp.w && gt + gb > a.vp.h);   // the glass is a little wider than the picture, and taller (black above and below it)
    CHECK(gl + gr < a.vp.w + 4 * S);
    CHECK(std::abs(gl - gr) <= 1 && std::abs(gt - gb) <= 1);   // centred on the picture
    // black glass directly above and below the picture, inside the 4:3 shape
    CHECK(lumOf(a.at(cx, a.vp.y - 3)) < 0.05f && lumOf(a.at(cx, a.vp.y + a.vp.h + 2)) < 0.05f);
    // outside the glass is the dark recess, then the plastic; the wall behind is very dark
    CHECK(lumOf(a.at(cx - gl - S, cy)) > 0.03f && lumOf(a.at(cx - gl - S, cy)) < 0.22f);
    CHECK(isPlastic(a.at(cx - gl - 5 * S, cy)));
    CHECK(lumOf(a.at(4, 4)) < 0.12f && lumOf(a.at(a.w - 5, a.h - 5)) < 0.12f);
    CHECK(nearColour(a.at(cx - gl - 6 * S, cy), 0.80f, 0.77f, 0.69f, 0.12f));   // platinum beige
    // the picture's own place is black (it is never shown)
    CHECK(a.at(a.vp.x, a.vp.y) == 0xFF000000u && a.at(a.vp.x + a.vp.w - 1, a.vp.y + a.vp.h - 1) == 0xFF000000u);
    // the chin has a green power light
    bool led = false;
    for (int y = a.vp.y + a.vp.h; y < a.h && !led; ++y)
        for (int x = a.w / 2; x < a.w && !led; ++x) {
            const std::uint32_t p = a.at(x, y);
            led = ((p >> 8) & 0xFF) > 230 && ((p >> 16) & 0xFF) < 150 && (p & 0xFF) < 190;
        }
    CHECK(led);
    // THE HOUSING NEVER STRETCHES: at the same scale the housing is exactly the same size in a 16:9, a 21:9 and a 32:9 window, only the wall around it grows
    const Extents e16 = housingExtents(a);
    const Art wide = makeArt(Background::CrtBezel, 2560, 1080, nullptr), ultra = makeArt(Background::CrtBezel, 5120, 1080, nullptr), tall = makeArt(Background::CrtBezel, 1300, 1080, nullptr);
    for (const Art* other : {&wide, &ultra, &tall}) {
        CHECK(other->vp.scale == 4);
        const Extents e = housingExtents(*other);
        std::printf("    housing in a %d x %d window: %d x %d\n", other->w, other->h, e.right - e.left + 1, e.bottom - e.top + 1);
        CHECK(e.right - e.left == e16.right - e16.left && e.bottom - e.top == e16.bottom - e16.top);
    }
    const int hw = e16.right - e16.left + 1, hh = e16.bottom - e16.top + 1;
    std::printf("    housing %d x %d pixels (ratio %.3f) at scale %d\n", hw, hh, static_cast<double>(hw) / hh, S);
    CHECK(std::fabs(static_cast<double>(hw) / hh - 304.0 / 241.0) < 0.02);   // a fixed shape
    // fixed shape also from window to window of other sizes at other scales: the ratio is the same
    const Art big = makeArt(Background::CrtBezel, 3440, 1440, nullptr);
    const Extents eb = housingExtents(big);
    CHECK(std::fabs(static_cast<double>(eb.right - eb.left + 1) / (eb.bottom - eb.top + 1) - static_cast<double>(hw) / hh) < 0.02);
    // the same input gives the same picture, and drawing it is quick enough to follow a window being dragged
    const auto t0 = std::chrono::steady_clock::now();
    const Art again = makeArt(Background::CrtBezel, 1920, 1080, nullptr);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("    drawing the bezel for a 1920 x 1080 window: %.0f ms\n", ms);
    CHECK(again.px == a.px);
    CHECK(ms < 600.0);
}

TEST(desktop_art_spans_the_window_with_a_menu_bar_and_holds_the_game_in_a_titled_window) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    for (const SIZE& s : {SIZE{1920, 1080}, SIZE{2560, 1080}, SIZE{5120, 1440}, SIZE{1024, 768}}) {
        const Art a = makeArt(Background::Desktop, s.cx, s.cy, haveFont ? &rom : nullptr);
        const int S = a.vp.scale;
        // the menu bar runs the whole width of the window, the desktop pattern fills everything else: it stretches to the edges
        int barLight = 0;
        for (int x = 0; x < a.w; ++x) barLight += lumOf(a.at(x, 2)) > 0.9f;
        CHECK(barLight >= a.w * 99 / 100);
        CHECK(lumOf(a.at(3, a.h - 4)) > 0.4f && lumOf(a.at(3, a.h - 4)) < 0.7f && lumOf(a.at(a.w - 4, a.h - 4)) < 0.7f);   // the soft blue-grey pattern at the bottom corners
        const std::uint32_t c = a.at(3, a.h - 4);
        CHECK(static_cast<int>(c & 0xFF) > static_cast<int>((c >> 16) & 0xFF) + 10);   // bluish
        // the window around the picture: white paper, a black outline, the picture's place black
        CHECK(a.at(a.vp.x, a.vp.y) == 0xFF000000u);
        CHECK(lumOf(a.at(a.vp.x - 2 * S, a.vp.y + a.vp.h / 2)) > 0.9f);   // white frame beside the picture
        int blackOutline = 0;
        for (int x = a.vp.x - 3 * S; x < a.vp.x + a.vp.w + 3 * S; ++x) blackOutline += lumOf(a.at(x, a.vp.y - 11 * S + 0)) < 0.2f;
        CHECK(blackOutline > a.vp.w);   // the window's top outline
        if (haveFont) {   // the words: the menu bar and the title
            int ink = 0;
            for (int y = 0; y < 8 * S; ++y)
                for (int x = 0; x < a.w / 2; ++x) ink += lumOf(a.at(x, y)) < 0.3f;
            CHECK(ink > 200 * S / 4);
            int titleInk = 0;
            for (int y = a.vp.y - 11 * S; y < a.vp.y - 2 * S; ++y)
                for (int x = a.w / 2 - 12 * S; x < a.w / 2 + 12 * S; ++x) titleInk += lumOf(a.at(x, y)) < 0.3f;
            CHECK(titleInk > 100);
        }
        // the window is the same shape in every window: it is the picture's frame, not the window's
        std::printf("    desktop %d x %d: picture scale %d at %d,%d\n", s.cx, s.cy, S, a.vp.x, a.vp.y);
    }
    const Art noFont = makeArt(Background::Desktop, 1280, 720, nullptr);   // without the font the words are left out, everything else is there
    CHECK(lumOf(noFont.at(5, 2)) > 0.9f && noFont.at(noFont.vp.x, noFont.vp.y) == 0xFF000000u);
    std::vector<std::uint32_t> none;
    app::ArtInput bad;
    bad.kind = Background::Black;
    bad.width = 100;
    bad.height = 100;
    bad.viewport = app::computeViewport(100, 100);
    CHECK(!app::renderBackgroundArt(bad, none));   // only the framed backgrounds have art
    bad.kind = Background::CrtBezel;
    bad.width = 0;
    CHECK(!app::renderBackgroundArt(bad, none));
}

TEST(framed_backgrounds_in_the_window_leave_the_picture_exact_and_the_frame_around_it) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    if (haveFont) w.setMenuFont(rom);
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1920, 1080);
    pump(40);
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    for (Background kind : {Background::CrtBezel, Background::Desktop}) {
        w.setBackground(kind);
        CHECK(w.captureFrame(got, cw, ch) && cw == 1920 && ch == 1080);
        const GameWindow::RenderInfo ri = w.renderInfo();
        CHECK(ri.viewport.scale == 4 && ri.gameW == 280 && ri.gameH == 192);   // one scale down from the unframed 5: the frame needs its room
        // the picture: exactly the game's picture at that place
        std::array<std::uint32_t, 280 * 192> game{};
        video::renderArgb(page, game);
        std::size_t bad = 0;
        for (int y = 0; y < ri.viewport.h; ++y)
            for (int x = 0; x < ri.viewport.w; ++x) bad += at(got, cw, ri.viewport.x + x, ri.viewport.y + y) != (game[static_cast<std::size_t>(y / 4) * 280 + static_cast<std::size_t>(x / 4)] & 0xFFFFFF);
        std::printf("    %s: picture scale %d at %d,%d, %zu picture pixels differ\n", app::backgroundLabel(kind), ri.viewport.scale, ri.viewport.x, ri.viewport.y, bad);
        CHECK(bad == 0);
        // and the frame is the art, pixel for pixel
        Art art;
        art.w = cw;
        art.h = ch;
        art.vp = ri.viewport;
        app::ArtInput in;
        in.kind = kind;
        in.width = cw;
        in.height = ch;
        in.viewport = ri.viewport;
        in.font = haveFont ? &rom : nullptr;
        CHECK(app::renderBackgroundArt(in, art.px));
        std::size_t artBad = 0;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                const bool inside = x >= ri.viewport.x && x < ri.viewport.x + ri.viewport.w && y >= ri.viewport.y && y < ri.viewport.y + ri.viewport.h;
                if (!inside) artBad += (at(got, cw, x, y) != (art.at(x, y) & 0xFFFFFF));
            }
        CHECK(artBad == 0);
    }
    // the picture and the pause menu's mouse mapping use the framed place: choosing Background in the menu with the mouse (the picture is not where the unframed one would be)
    w.setBackground(Background::CrtBezel);
    const HWND h = w.hwnd();
    const auto click = [&](int px, int py) {   // a click on a picture position, mapped through the picture's place NOW (it moves when the background changes)
        const app::Viewport v = w.renderInfo().viewport;
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(static_cast<short>(v.x + px * v.w / 280), static_cast<short>(v.y + py * v.h / 192)));
    };
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    click(mainItem(2).x, mainItem(2).y);
    CHECK(w.menuOpen());
    click(graphicsItem(3).x, graphicsItem(3).y);   // the Background entry: next
    CHECK(w.background() == Background::Desktop);
    click(graphicsItem(3).x, graphicsItem(3).y);
    CHECK(w.background() == Background::Black);
    click(graphicsItem(3).x, graphicsItem(3).y);
    CHECK(w.background() == Background::AmbientGlow);
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen());
    // the monitor is the same size in a very wide window; the picture keeps its scale
    w.setBackground(Background::CrtBezel);
    setClient(w.hwnd(), 2560, 1080);
    pump(40);
    CHECK(w.captureFrame(got, cw, ch) && cw == 2560 && w.renderInfo().viewport.scale == 4);
    Art wideShot;
    wideShot.w = cw;
    wideShot.h = ch;
    wideShot.vp = w.renderInfo().viewport;
    for (std::size_t i = 0; i < got.size(); ++i) wideShot.px.push_back(got[i] | 0xFF000000u);
    const Art ref = makeArt(Background::CrtBezel, 1920, 1080, nullptr);
    const Extents a16 = housingExtents(ref), a21 = housingExtents(wideShot);
    CHECK(a21.right - a21.left == a16.right - a16.left && a21.bottom - a21.top == a16.bottom - a16.top);
}

// ---- TASK-034-7: the Apple II desktop's window can be moved and resized ----
namespace {

using app::DeskHit;
using app::FrameState;

void mouse(HWND h, UINT msg, int x, int y, WPARAM wp = 0) { SendMessageW(h, msg, wp, MAKELPARAM(static_cast<short>(x), static_cast<short>(y))); }

void dragBy(HWND h, int fromX, int fromY, int dx, int dy, int steps = 5) {
    mouse(h, WM_LBUTTONDOWN, fromX, fromY, MK_LBUTTON);
    for (int i = 1; i <= steps; ++i) mouse(h, WM_MOUSEMOVE, fromX + dx * i / steps, fromY + dy * i / steps, MK_LBUTTON);
    mouse(h, WM_LBUTTONUP, fromX + dx, fromY + dy);
}

// the picture and the frame of a captured frame are exactly what they must be at the window's present place
void checkDesktopFrame(GameWindow& w, const hires::Page& page, const core::CharacterRom* rom) {
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    CHECK(w.captureFrame(got, cw, ch));
    const app::Viewport vp = w.renderInfo().viewport;
    std::array<std::uint32_t, 280 * 192> game{};
    video::renderArgb(page, game);
    std::size_t bad = 0;
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) bad += at(got, cw, vp.x + x, vp.y + y) != (game[static_cast<std::size_t>(y / vp.scale) * 280 + static_cast<std::size_t>(x / vp.scale)] & 0xFFFFFF);
    CHECK(bad == 0);
    std::vector<std::uint32_t> art;
    app::ArtInput in;
    in.kind = Background::Desktop;
    in.width = cw;
    in.height = ch;
    in.viewport = vp;
    in.font = rom && rom->loaded ? rom : nullptr;
    CHECK(app::renderBackgroundArt(in, art));
    std::size_t artBad = 0;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x)
            if (!(x >= vp.x && x < vp.x + vp.w && y >= vp.y && y < vp.y + vp.h)) artBad += at(got, cw, x, y) != (art[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF);
    CHECK(artBad == 0);
}

}  // namespace

TEST(desktop_window_layout_state_moves_resizes_and_stays_inside_the_window) {
    const int cw = 1920, ch = 1080;
    const app::Viewport home = app::computeViewportFor(Background::Desktop, cw, ch);
    CHECK(home.scale == 4 && home.x == 400 && home.y == 188);                                    // the default: the largest scale, centred
    CHECK(app::computeViewportFor(Background::Desktop, cw, ch, FrameState{}).x == home.x);
    // a chosen offset moves the picture by that many game pixels
    FrameState st;
    st.offX = 10.0f;
    st.offY = -5.0f;
    const app::Viewport moved = app::computeViewportFor(Background::Desktop, cw, ch, st);
    CHECK(moved.scale == 4 && moved.x == home.x + 40 && moved.y == home.y - 20);
    // however far it is pushed, the whole desktop window stays in the window and below the menu bar
    for (const float farX : {-5000.0f, 5000.0f})
        for (const float farY : {-5000.0f, 5000.0f}) {
            FrameState f;
            f.offX = farX;
            f.offY = farY;
            const app::Viewport v = app::computeViewportFor(Background::Desktop, cw, ch, f);
            const app::DeskRect win = app::desktopWindowRect(v);
            CHECK(win.x0 >= 0 && win.x1 <= cw && win.y1 <= ch && win.y0 >= 8 * v.scale);
        }
    // a chosen smaller scale is used; a larger one than fits is the largest that fits
    FrameState shrunk;
    shrunk.scale = 2;
    CHECK(app::computeViewportFor(Background::Desktop, cw, ch, shrunk).scale == 2);
    FrameState huge;
    huge.scale = 9;
    CHECK(app::computeViewportFor(Background::Desktop, cw, ch, huge).scale == 4);
    CHECK(app::computeViewportFor(Background::Desktop, 1280, 720, shrunk).scale == 2 && app::computeViewportFor(Background::Desktop, 1000, 400, shrunk).scale == 1);   // the window got smaller than the chosen scale allows
    // the state for a wanted place gives that place back
    const FrameState want = app::desktopStateFor(cw, ch, 3, 600, 300, 3);
    const app::Viewport at3 = app::computeViewportFor(Background::Desktop, cw, ch, want);
    CHECK(at3.scale == 3 && at3.x == 600 && at3.y == 300);
    // only the desktop uses it
    CHECK(app::computeViewportFor(Background::CrtBezel, cw, ch, st).x == app::computeViewportFor(Background::CrtBezel, cw, ch).x);
    CHECK(app::computeViewportFor(Background::Black, cw, ch, st).x == app::computeViewport(cw, ch).x);
    // where the mouse does what
    const app::Viewport v = home;
    const int S = v.scale;
    const app::DeskRect win = app::desktopWindowRect(v);
    CHECK(app::desktopHit(v, win.x0 + 1, win.y0 + 1, false) == DeskHit::Move);                                    // frame
    CHECK(app::desktopHit(v, v.x + v.w / 2, v.y - 6 * S, false) == DeskHit::Move);                                // title bar
    CHECK(app::desktopHit(v, v.x + v.w / 2, v.y + v.h / 2, false) == DeskHit::Move);                              // the picture, menu closed
    CHECK(app::desktopHit(v, v.x + v.w / 2, v.y + v.h / 2, true) == DeskHit::None);                               // the picture, menu open: the menu's
    CHECK(app::desktopHit(v, v.x + v.w / 2, v.y - 6 * S, true) == DeskHit::Move);                                 // the title bar still moves it with the menu open
    const app::DeskRect zoom = app::desktopZoomBox(v);
    CHECK(app::desktopHit(v, (zoom.x0 + zoom.x1) / 2, (zoom.y0 + zoom.y1) / 2, false) == DeskHit::Zoom);
    const app::DeskRect grow = app::desktopGrowBox(v);
    CHECK(app::desktopHit(v, (grow.x0 + grow.x1) / 2, (grow.y0 + grow.y1) / 2, false) == DeskHit::Grow && app::desktopHit(v, (grow.x0 + grow.x1) / 2, (grow.y0 + grow.y1) / 2, true) == DeskHit::Grow);
    CHECK(app::desktopHit(v, v.x + v.w - 2, v.y + v.h - 2, false) == DeskHit::Grow);   // the corner of the picture helps to grab it ...
    CHECK(app::desktopHit(v, v.x + v.w - 2, v.y + v.h - 2, true) == DeskHit::None);    // ... but not while the menu has the picture
    CHECK(app::desktopHit(v, 5, 500, false) == DeskHit::None && app::desktopHit(v, win.x1 + 2, win.y0 + 5 * S, false) == DeskHit::None);   // the bare desktop
    CHECK(app::desktopHit(app::computeViewport(200, 140), 50, 50, false) == DeskHit::None);   // no frame, nothing to grab
}

TEST(desktop_window_is_dragged_by_its_title_bar_frame_and_picture_and_the_frame_follows) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    if (haveFont) w.setMenuFont(rom);
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1920, 1080);
    pump(40);
    w.setBackground(Background::Desktop);
    const HWND h = w.hwnd();
    const app::Viewport home = w.renderInfo().viewport;
    const int S = home.scale;
    CHECK(S == 4);
    // the title bar
    dragBy(h, home.x + home.w / 2, home.y - 6 * S, 120, 40);
    app::Viewport v = w.renderInfo().viewport;
    std::printf("    dragged the title bar by 120, 40: the picture moved by %d, %d\n", v.x - home.x, v.y - home.y);
    CHECK(v.scale == S && v.x == home.x + 120 && v.y == home.y + 40);
    checkDesktopFrame(w, page, &rom);   // the picture is still exact and the whole frame was drawn again for the new place
    // the frame (the window's border), the other way
    dragBy(h, v.x - 2 * S, v.y + v.h / 2, -300, -20);
    app::Viewport v2 = w.renderInfo().viewport;
    CHECK(v2.x == v.x - 300 && v2.y == v.y - 20);
    // the picture itself, with the menu closed
    dragBy(h, v2.x + v2.w / 2, v2.y + v2.h / 2, 50, 30);
    app::Viewport v3 = w.renderInfo().viewport;
    CHECK(v3.x == v2.x + 50 && v3.y == v2.y + 30);
    checkDesktopFrame(w, page, &rom);
    // far beyond the edges: the window stops at the menu bar and the window's edges
    dragBy(h, v3.x + v3.w / 2, v3.y - 6 * S, -5000, -5000, 10);
    app::Viewport top = w.renderInfo().viewport;
    CHECK(top.x - 3 * S >= 0 && top.y - 11 * S >= 8 * S);
    dragBy(h, top.x + top.w / 2, top.y - 6 * S, 5000, 5000, 10);
    app::Viewport bottom = w.renderInfo().viewport;
    CHECK(bottom.x + bottom.w + 3 * S <= 1920 && bottom.y + bottom.h + 3 * S <= 1080);
    // with the pause menu open the picture belongs to the menu (no drag), the title bar still moves the window
    SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen());
    const app::Viewport before = w.renderInfo().viewport;
    dragBy(h, before.x + before.w / 2, before.y + before.h - 5 * S, 60, 60);   // inside the picture: no entry is there; nothing moves
    CHECK(w.renderInfo().viewport.x == before.x && w.renderInfo().viewport.y == before.y);
    dragBy(h, before.x + before.w / 2, before.y - 6 * S, -40, -10);
    CHECK(w.renderInfo().viewport.x == before.x - 40 && w.renderInfo().viewport.y == before.y - 10);
    // the menu's mouse mapping follows the window: a click on the menu's first entry at its new place chooses it (Resume closes the menu)
    const app::Viewport vm = w.renderInfo().viewport;
    mouse(h, WM_LBUTTONDOWN, vm.x + mainItem(0).x * vm.w / 280, vm.y + mainItem(0).y * vm.h / 192, MK_LBUTTON);
    mouse(h, WM_LBUTTONUP, vm.x + mainItem(0).x * vm.w / 280, vm.y + mainItem(0).y * vm.h / 192);
    CHECK(!w.menuOpen());
    // other backgrounds do not have a window to move: the mouse does nothing to the layout
    w.setBackground(Background::CrtBezel);
    const FrameState saved = w.desktopState();
    const app::Viewport bz = w.renderInfo().viewport;
    dragBy(h, bz.x + bz.w / 2, bz.y + bz.h / 2, 100, 100);
    CHECK(w.desktopState() == saved && w.renderInfo().viewport.x == bz.x);
}

TEST(desktop_window_is_resized_by_its_grow_box_in_whole_scales_and_the_zoom_box_fits_it_again) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    if (haveFont) w.setMenuFont(rom);
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1920, 1080);
    pump(40);
    w.setBackground(Background::Desktop);
    const HWND h = w.hwnd();
    const app::Viewport home = w.renderInfo().viewport;
    CHECK(home.scale == 4);
    // the grow box: a drag up and to the left makes the picture smaller, in whole scales, its top left stays
    app::DeskRect grow = app::desktopGrowBox(home);
    const int gx = (grow.x0 + grow.x1) / 2, gy = (grow.y0 + grow.y1) / 2;
    dragBy(h, gx, gy, -2 * 280 - 20, -2 * 192 - 10);   // about two scales smaller
    app::Viewport shrunk = w.renderInfo().viewport;
    std::printf("    grow box dragged up and left: scale %d -> %d, top left %d,%d -> %d,%d\n", home.scale, shrunk.scale, home.x, home.y, shrunk.x, shrunk.y);
    CHECK(shrunk.scale == 2 && shrunk.w == 560 && shrunk.h == 384);
    CHECK(shrunk.x == home.x && shrunk.y == home.y);
    CHECK(w.desktopState().scale == 2);
    checkDesktopFrame(w, page, &rom);
    // bigger again: three scales up; it cannot grow past the window, and when it reaches the largest that fits it is "the largest" again
    grow = app::desktopGrowBox(shrunk);
    dragBy(h, (grow.x0 + grow.x1) / 2, (grow.y0 + grow.y1) / 2, 3 * 280, 3 * 192);
    app::Viewport big = w.renderInfo().viewport;
    CHECK(big.scale == 4 && w.desktopState().scale == 0);
    CHECK(big.x - 3 * 4 >= 0 && big.x + big.w + 3 * 4 <= 1920 && big.y + big.h + 3 * 4 <= 1080);
    // one scale smaller by a shrunk drag; the smallest is 1x
    grow = app::desktopGrowBox(big);
    dragBy(h, (grow.x0 + grow.x1) / 2, (grow.y0 + grow.y1) / 2, -300, -200);
    CHECK(w.renderInfo().viewport.scale == 3);
    grow = app::desktopGrowBox(w.renderInfo().viewport);
    dragBy(h, (grow.x0 + grow.x1) / 2, (grow.y0 + grow.y1) / 2, -4000, -4000);
    CHECK(w.renderInfo().viewport.scale == 1);
    checkDesktopFrame(w, page, &rom);
    // a window resized by the user (the program's own window) keeps the chosen scale as long as it fits, and takes less when it does not
    setClient(h, 1000, 600);
    pump(30);
    CHECK(w.renderInfo().viewport.scale == 1);
    FrameState two;
    two.scale = 3;
    w.setDesktopState(two);
    setClient(h, 1920, 1080);
    pump(30);
    CHECK(w.renderInfo().viewport.scale == 3);
    setClient(h, 1000, 600);
    pump(30);
    CHECK(w.renderInfo().viewport.scale == 2);   // 3 no longer fits in 1000 x 600
    setClient(h, 1920, 1080);
    pump(30);
    CHECK(w.renderInfo().viewport.scale == 3);   // and it comes back when the window is big again
    // the zoom box: the largest size, centred
    dragBy(h, w.renderInfo().viewport.x + 100, w.renderInfo().viewport.y - 6 * 3, 30, 30);
    const app::DeskRect zb = app::desktopZoomBox(w.renderInfo().viewport);
    mouse(h, WM_LBUTTONDOWN, (zb.x0 + zb.x1) / 2, (zb.y0 + zb.y1) / 2, MK_LBUTTON);
    mouse(h, WM_LBUTTONUP, (zb.x0 + zb.x1) / 2, (zb.y0 + zb.y1) / 2);
    const app::Viewport fitted = w.renderInfo().viewport;
    CHECK(fitted.scale == 4 && fitted.x == home.x && fitted.y == home.y && w.desktopState() == FrameState{});
    // the menu bar and window are still the art at the final place
    checkDesktopFrame(w, page, &rom);
}

TEST(desktop_window_place_and_size_are_kept_in_the_settings_and_restored) {
    const auto dir = scratchDir("desktopwindow");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;
    start.background = Background::Desktop;
    app::Viewport placed;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, start);
        setClient(w.hwnd(), 1920, 1080);
        pump(40);
        const app::Viewport home = w.renderInfo().viewport;
        dragBy(w.hwnd(), home.x + home.w / 2, home.y - 6 * home.scale, 100, 20);
        const app::DeskRect grow = app::desktopGrowBox(w.renderInfo().viewport);
        dragBy(w.hwnd(), (grow.x0 + grow.x1) / 2, (grow.y0 + grow.y1) / 2, -300, -200);
        placed = w.renderInfo().viewport;
        std::printf("    placed: scale %d at %d,%d\n", placed.scale, placed.x, placed.y);
        CHECK(placed.scale == 3);
        const Settings s = store.load();
        CHECK(s.desktopScale == 3 && std::fabs(s.desktopX) < 200.0f);   // written at the end of each drag
    }
    const Settings kept = store.load();
    CHECK(kept.background == Background::Desktop && kept.desktopScale == 3);
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, kept);
        setClient(w.hwnd(), 1920, 1080);
        pump(40);
        const app::Viewport again = w.renderInfo().viewport;
        std::printf("    after the restart: scale %d at %d,%d\n", again.scale, again.x, again.y);
        CHECK(again.scale == placed.scale && again.x == placed.x && again.y == placed.y);   // the window is where the user left it
    }
    // a damaged value is ignored
    CHECK(SettingsStore::parse("desktop_scale=-4\ndesktop_x=abc\ndesktop_y=99999\n").desktopScale == 0);
    CHECK(SettingsStore::parse("desktop_x=1.5\ndesktop_y=-2.25\ndesktop_scale=2\n").desktopY == -2.25f);
    Settings round;
    round.desktopScale = 2;
    round.desktopX = 7.25f;
    round.desktopY = -3.5f;
    const Settings back = SettingsStore::parse(SettingsStore::format(round));
    CHECK(back.desktopScale == 2 && back.desktopX == 7.25f && back.desktopY == -3.5f);
    std::filesystem::remove_all(dir);
}

TEST(desktop_window_in_a_borderless_program_window_takes_the_mouse_and_the_bare_desktop_moves_the_program) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    setClient(w.hwnd(), 1920, 1080);
    w.setBorders(false);
    w.setBackground(Background::Desktop);
    pump(40);
    const app::Viewport v = w.renderInfo().viewport;
    POINT o{0, 0};
    ClientToScreen(w.hwnd(), &o);
    const auto hit = [&](int cx, int cy) { return static_cast<int>(SendMessageW(w.hwnd(), WM_NCHITTEST, 0, MAKELPARAM(static_cast<short>(o.x + cx), static_cast<short>(o.y + cy)))); };
    CHECK(hit(v.x + v.w / 2, v.y - 6 * v.scale) == HTCLIENT);   // the title bar: the desktop window's
    CHECK(hit(v.x + v.w / 2, v.y + v.h / 2) == HTCLIENT);      // the picture
    CHECK(hit(300, 600) == HTCAPTION);                           // the bare desktop: moves the program's window
    CHECK(hit(1, 540) == HTLEFT);                                // and the program's own edges still resize it
    w.setBackground(Background::Black);
    CHECK(hit(v.x + v.w / 2, 540) == HTCAPTION);                 // with another background the picture moves the program's window as before
}

TEST(desktop_window_moving_and_resizing_change_nothing_in_the_game_or_its_clock) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int moves = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        setClient(w.hwnd(), 1920, 1080);
        w.setBackground(Background::Desktop);
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        while (!done) {
            if (disturb) {
                const app::Viewport v = w.renderInfo().viewport;
                dragBy(w.hwnd(), v.x + v.w / 2, v.y - 6 * v.scale, (res.moves % 2 ? -37 : 41), (res.moves % 3 ? 11 : -13), 3);
                if (res.moves % 7 == 6) {
                    const app::DeskRect g = app::desktopGrowBox(w.renderInfo().viewport);
                    dragBy(w.hwnd(), (g.x0 + g.x1) / 2, (g.y0 + g.y1) / 2, (res.moves % 2 ? 280 : -280), (res.moves % 2 ? 192 : -192), 3);
                }
                ++res.moves;
            }
            pump(5);
        }
        worker.join();
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks; %d drags (and resizes) of the desktop window while it ran; page equal %d\n", kTicks, disturbed.moves, plain.page == disturbed.page);
    CHECK(disturbed.moves >= 6);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    setClient(w.hwnd(), 1920, 1080);
    w.setBackground(Background::Desktop);
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int moves = 0;
    while (!done) {
        const app::Viewport v = w.renderInfo().viewport;
        dragBy(w.hwnd(), v.x + v.w / 2, v.y - 6 * v.scale, (moves % 2 ? -50 : 50), 10, 4);
        ++moves;
        pump(10);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d drags in 0.8 s; cycles handed out %lld, exact %lld, skipped %lld\n", moves, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(moves >= 10);
    CHECK(handed == exact && clock.skipped() == 0);
}

// ---- TASK-034-8: Colour Mode: Original Colour / Native Black & White (green phosphor, 560 dot positions, half-dot shift, slight softness) ----
#include "../src/app/colourmode.h"
#include "../src/video/monochrome.h"

namespace {

using app::ColourMode;

std::vector<std::uint8_t> dotsOf(const hires::Page& p) {
    std::vector<std::uint8_t> d(static_cast<std::size_t>(video::kDotsW) * video::kDotsH);
    video::hiresDots(p, d);
    return d;
}

std::size_t dotAt(const std::vector<std::uint8_t>& d, int pos, int y) { return d[static_cast<std::size_t>(y) * video::kDotsW + static_cast<std::size_t>(pos)]; }

}  // namespace

TEST(colour_mode_names_cycle_and_the_settings_file_keeps_the_choice) {
    CHECK(app::kColourModeCount == 2);
    CHECK(std::string(app::colourModeKey(ColourMode::Original)) == "original" && std::string(app::colourModeKey(ColourMode::NativeMono)) == "mono");
    CHECK(std::string(app::colourModeLabel(ColourMode::Original)) == "ORIGINAL COLOUR" && std::string(app::colourModeLabel(ColourMode::NativeMono)) == "NATIVE BLACK & WHITE");
    CHECK(app::nextColourMode(ColourMode::Original, 1) == ColourMode::NativeMono && app::nextColourMode(ColourMode::NativeMono, 1) == ColourMode::Original);
    CHECK(app::nextColourMode(ColourMode::Original, -1) == ColourMode::NativeMono);
    ColourMode m = ColourMode::Original;
    CHECK(app::parseColourMode("mono", m) && m == ColourMode::NativeMono && !app::parseColourMode("green", m) && m == ColourMode::NativeMono);
    Settings s;
    CHECK(s.colourMode == ColourMode::Original);   // the default: nothing changes
    s.colourMode = ColourMode::NativeMono;
    CHECK(SettingsStore::parse(SettingsStore::format(s)).colourMode == ColourMode::NativeMono);
    CHECK(SettingsStore::parse("colour_mode=MONO\n").colourMode == ColourMode::NativeMono && SettingsStore::parse("colour_mode=purple\n").colourMode == ColourMode::Original);
}

TEST(monochrome_hires_dots_are_two_positions_wide_and_a_palette_byte_is_half_a_dot_to_the_right) {
    hires::Page p;
    p.clear(0);
    const std::size_t row0 = hires::rowOffset(0), row1 = hires::rowOffset(1), row2 = hires::rowOffset(2), row3 = hires::rowOffset(3);
    p.set(row0, 0x01);        // dot 0, no palette bit
    p.set(row1, 0x81);        // dot 0, palette bit: half a dot to the right
    p.set(row2, 0x00);
    p.set(row2 + 0, 0x7F);    // seven dots in a row: a solid bar of 14 positions
    p.set(row3 + 5, 0x40);    // dot 6 of byte 5 = dot 41, no palette bit
    p.set(row3 + 6, 0x81);    // a palette byte after it: its first dot (dot 42) is one position to the right of where it would be, and touches the dot before
    const auto d = dotsOf(p);
    CHECK(dotAt(d, 0, 0) == 1 && dotAt(d, 1, 0) == 1 && dotAt(d, 2, 0) == 0);                       // two positions
    CHECK(dotAt(d, 0, 1) == 0 && dotAt(d, 1, 1) == 1 && dotAt(d, 2, 1) == 1 && dotAt(d, 3, 1) == 0);   // shifted by one
    for (int pos = 0; pos < 14; ++pos) CHECK(dotAt(d, pos, 2) == 1);
    CHECK(dotAt(d, 14, 2) == 0);
    CHECK(dotAt(d, 82, 3) == 1 && dotAt(d, 83, 3) == 1 && dotAt(d, 84, 3) == 0 && dotAt(d, 85, 3) == 1 && dotAt(d, 86, 3) == 1);   // dot 41 at 82-83; dot 42 shifted: 85-86 (a gap of one position)
    // the last dot of a palette byte at the end of a line is cut at the edge
    p.clear(0);
    p.set(row0 + 39, 0xC0);   // dot 279 (bit 6) with the palette bit: positions 559 and 560
    const auto e = dotsOf(p);
    CHECK(dotAt(e, 559, 0) == 1 && dotAt(e, 558, 0) == 0);
    // nothing lit, nothing drawn
    p.clear(0x80);   // black with the palette bit set (the game's own clear)
    const auto black = dotsOf(p);
    for (auto v : black) CHECK(v == 0);
}

TEST(monochrome_dots_of_a_hires_picture_are_exactly_the_lit_dots_none_lost_none_added) {
    hires::Page p;
    std::uint32_t s = 4242;
    for (std::size_t i = 0; i < hires::kPageBytes; ++i) {
        s = s * 1664525u + 1013904223u;
        p.set(i, static_cast<std::uint8_t>(s >> 24));
    }
    const auto d = dotsOf(p);
    // build the expected set of positions independently: for every lit bit, its two positions
    std::vector<std::uint8_t> want(d.size(), 0);
    for (int y = 0; y < 192; ++y)
        for (int col = 0; col < 40; ++col) {
            const std::uint8_t b = p.byte(hires::rowOffset(y) + static_cast<std::size_t>(col));
            for (int k = 0; k < 7; ++k)
                if ((b >> k) & 1) {
                    const int pos = (col * 7 + k) * 2 + ((b & 0x80) ? 1 : 0);
                    for (int q = pos; q < pos + 2; ++q)
                        if (q < 560) want[static_cast<std::size_t>(y) * 560 + static_cast<std::size_t>(q)] = 1;
                }
        }
    CHECK(d == want);
    // every dot of the colour picture is a dot of the monochrome one (the colour picture's lit pixels are the lit bits)
    std::array<std::uint32_t, 280 * 192> colour{};
    video::renderArgb(p, colour);
    std::size_t lost = 0, litColour = 0;
    for (int y = 0; y < 192; ++y)
        for (int x = 0; x < 280; ++x)
            if ((colour[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] & 0xFFFFFF) != 0 && ((p.byte(hires::rowOffset(y) + static_cast<std::size_t>(x / 7)) >> (x % 7)) & 1) != 0) {   // (the lit bits; the colour picture also fills the unlit pixel between two lit ones of the same colour)
                ++litColour;
                const int shift = (p.byte(hires::rowOffset(y) + static_cast<std::size_t>(x / 7)) & 0x80) ? 1 : 0;
                const int pos = 2 * x + shift;
                lost += dotAt(d, pos, y) == 0;
            }
    std::printf("    %zu lit dots of the colour picture, %zu of them missing in the monochrome one\n", litColour, lost);
    CHECK(litColour > 10000 && lost == 0);
}

TEST(monochrome_text_lores_and_other_pictures_make_their_dots) {
    std::vector<std::uint8_t> bitmap(280 * 192, 0), dots(static_cast<std::size_t>(video::kDotsW) * video::kDotsH);
    bitmap[5 * 280 + 10] = 1;
    video::bitmapDots(bitmap, dots);
    std::size_t lit = 0;
    for (auto v : dots) lit += v;
    CHECK(lit == 2 && dotAt(dots, 20, 5) == 1 && dotAt(dots, 21, 5) == 1);   // text: two positions per dot, no shift
    // lo-res: colour 0 is dark, colour 15 solid, the others patterns of their four bits; every row of a block is the same
    std::vector<std::uint8_t> page(1024, 0);
    page[0] = 0xF0;   // top block colour 0, bottom block colour 15
    page[1] = 0x55;   // colour 5 in both halves
    page[2] = 0xAA;   // colour 10
    video::loresDots(page, dots);
    int top0 = 0, bottom0 = 0, lit5 = 0, lit10 = 0;
    for (int p = 0; p < 14; ++p) {
        top0 += static_cast<int>(dotAt(dots, p, 0));
        bottom0 += static_cast<int>(dotAt(dots, p, 4));
        lit5 += static_cast<int>(dotAt(dots, 14 + p, 0));
        lit10 += static_cast<int>(dotAt(dots, 28 + p, 0));
    }
    std::printf("    lo-res blocks of 14 positions: colour 0 -> %d lit, colour 15 -> %d, colour 5 -> %d, colour 10 -> %d\n", top0, bottom0, lit5, lit10);
    CHECK(top0 == 0 && bottom0 == 14);
    CHECK(lit5 >= 6 && lit5 <= 8 && lit10 >= 6 && lit10 <= 8 && lit5 + lit10 >= 13);   // about half the positions: a grey of half brightness
    for (int y = 1; y < 4; ++y)
        for (int p = 0; p < 14; ++p) CHECK(dotAt(dots, 14 + p, y) == dotAt(dots, 14 + p, 0));
    CHECK(dotAt(dots, 14, 0) != dotAt(dots, 15, 0) || dotAt(dots, 15, 0) != dotAt(dots, 16, 0));   // a pattern, not a bar
    // another picture: any light is a dot
    std::vector<std::uint32_t> argb(280 * 192, 0xFF000000u);
    argb[7 * 280 + 3] = 0xFF010000u;
    video::argbDots(argb, dots);
    lit = 0;
    for (auto v : dots) lit += v;
    CHECK(lit == 2 && dotAt(dots, 6, 7) == 1);
}

TEST(monochrome_has_no_softness_and_the_phosphor_and_the_two_sizes_of_the_picture) {
    std::vector<std::uint8_t> dots(static_cast<std::size_t>(video::kDotsW) * video::kDotsH, 0), level(dots.size());
    // no softness: a position is fully lit or dark, whatever is next to it (the softness of a tube is the CRT filter's business)
    dots[10] = 1;
    dots[11] = 1;
    for (int p = 100; p < 120; ++p) dots[static_cast<std::size_t>(p)] = 1;
    for (int p = 200; p < 560; p += 4) {   // a dotted line: two on, two off
        dots[static_cast<std::size_t>(p)] = 1;
        dots[static_cast<std::size_t>(p + 1)] = 1;
    }
    video::levelsFromDots(dots, level);
    std::printf("    a lone dot: %d %d %d %d of 255; a dotted line alternates %d %d %d %d\n", level[9], level[10], level[11], level[12], level[200], level[201], level[202], level[203]);
    CHECK(level[9] == 0 && level[10] == 255 && level[11] == 255 && level[12] == 0);
    CHECK(level[99] == 0 && level[100] == 255 && level[119] == 255 && level[120] == 0);
    CHECK(level[200] == 255 && level[201] == 255 && level[202] == 0 && level[203] == 0 && level[204] == 255);
    std::size_t between = 0;
    for (auto v : level) between += v != 0 && v != 255;
    CHECK(between == 0);   // only black and full: nothing in between
    // the phosphor: green, black exactly black, brightness follows the level
    CHECK(video::phosphorArgb(0) == 0xFF000000u);
    const std::uint32_t full = video::phosphorArgb(255), half = video::phosphorArgb(128);
    const int fr = static_cast<int>((full >> 16) & 0xFF), fg = static_cast<int>((full >> 8) & 0xFF), fb = static_cast<int>(full & 0xFF);
    std::printf("    the phosphor at full brightness: %d, %d, %d (red, green, blue)\n", fr, fg, fb);
    CHECK(fg == 255 && fr < fg / 3 && fb < fg / 2 && fb > fr);   // green with a touch of blue
    CHECK(static_cast<int>((half >> 8) & 0xFF) > 120 && static_cast<int>((half >> 8) & 0xFF) < 136);
    // the two pictures of the same thing: 560 wide and 280 wide (each pixel the average of its two positions)
    std::vector<std::uint32_t> wide(level.size()), normal(280 * 192);
    video::phosphorImage(level, wide);
    video::phosphorImage280(level, normal);
    CHECK(wide[11] == video::phosphorArgb(level[11]));
    CHECK(normal[5] == video::phosphorArgb(static_cast<std::uint8_t>((level[10] + level[11] + 1) / 2)));
}

TEST(native_black_and_white_in_the_window_is_the_green_dot_picture_and_original_colour_is_untouched) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1440, 900);   // the scale is 4 (even): every dot position is exactly two screen pixels wide
    pump(40);
    std::vector<std::uint32_t> colourShot, monoShot;
    int cw = 0, ch = 0;
    CHECK(w.colourMode() == ColourMode::Original);
    CHECK(w.captureFrame(colourShot, cw, ch));
    CHECK(insideDiffers(colourShot, page, cw, ch) == 0);   // Original Colour: exactly the picture it always was
    w.setColourMode(ColourMode::NativeMono);
    CHECK(w.captureFrame(monoShot, cw, ch));
    const app::Viewport vp = app::computeViewport(cw, ch);
    CHECK(vp.scale == 4 || vp.scale == 5);
    if (vp.scale % 2 != 0) {
        std::printf("    (scale %d is odd: the exact comparison needs an even scale; skipped)\n", vp.scale);
        return;
    }
    // the expected picture, computed independently from the dots: positions, phosphor, nearest neighbour at 2 screen pixels per position (scale 4) or scale/2 in general
    const auto dots = dotsOf(page);
    std::vector<std::uint8_t> level(dots.size());
    video::levelsFromDots(dots, level);
    std::size_t bad = 0, litPixels = 0;
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) {
            const int pos = x / (vp.scale / 2);
            const std::uint32_t want = video::phosphorArgb(level[static_cast<std::size_t>(y / vp.scale) * 560 + static_cast<std::size_t>(pos)]) & 0xFFFFFF;
            const std::uint32_t got = at(monoShot, cw, vp.x + x, vp.y + y);
            bad += got != want;
            litPixels += want != 0;
        }
    std::printf("    Native Black & White at scale %d: %zu of %d picture pixels differ from the dot picture; %zu pixels lit\n", vp.scale, bad, vp.w * vp.h, litPixels);
    CHECK(bad == 0 && litPixels > 1000);
    // every pixel of the picture is a shade of the one green (no other hue anywhere in the picture)
    std::size_t offHue = 0;
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) {
            const std::uint32_t p = at(monoShot, cw, vp.x + x, vp.y + y);
            offHue += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p) && redOf(p) * 3 <= greenOf(p) + 2);
        }
    CHECK(offHue == 0);
    // going back gives exactly the colour picture again
    w.setColourMode(ColourMode::Original);
    std::vector<std::uint32_t> again;
    CHECK(w.captureFrame(again, cw, ch) && again == colourShot);
}

TEST(native_black_and_white_follows_the_game_the_menu_and_the_backgrounds) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    if (haveFont) w.setMenuFont(rom);
    // a text or lo-res screen given with its dots, and one without: both appear in the green
    std::vector<std::uint32_t> argb(280 * 192, 0xFF000000u);
    std::vector<std::uint8_t> bits(280 * 192, 0), dots(static_cast<std::size_t>(video::kDotsW) * video::kDotsH);
    for (int x = 20; x < 120; ++x) {
        argb[40 * 280 + static_cast<std::size_t>(x)] = 0xFFFFFFFFu;
        bits[40 * 280 + static_cast<std::size_t>(x)] = 1;
    }
    video::bitmapDots(bits, dots);
    setClient(w.hwnd(), 1440, 900);
    pump(30);
    w.setColourMode(ColourMode::NativeMono);
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    w.setImage(argb, dots);
    CHECK(w.captureFrame(got, cw, ch));
    app::Viewport vp = w.renderInfo().viewport;
    const std::uint32_t lineWith = at(got, cw, vp.x + 60 * vp.scale, vp.y + 40 * vp.scale + 1);
    CHECK(greenOf(lineWith) > 200 && redOf(lineWith) < 80);   // the text/lo-res line is green
    w.setImage(argb);                                          // the same without dot data: a dot with any light is lit
    CHECK(w.captureFrame(got, cw, ch));
    CHECK(at(got, cw, vp.x + 60 * vp.scale, vp.y + 40 * vp.scale + 1) == lineWith);
    // the pause menu in the green, and the glow and the frames follow the picture's colour
    w.setPage(busyPage());
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen() && w.captureFrame(got, cw, ch));
    std::size_t colourful = 0, white = 0;
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) {
            const std::uint32_t p = at(got, cw, vp.x + x, vp.y + y);
            colourful += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p));
            white += redOf(p) > 200 && greenOf(p) > 200 && blueOf(p) > 200;
        }
    CHECK(colourful == 0 && white == 0);   // the menu panel and the dimmed picture are all in the phosphor's green
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    w.setBackground(app::Background::AmbientGlow);
    CHECK(w.captureFrame(got, cw, ch));
    vp = w.renderInfo().viewport;
    const std::uint32_t barPx = at(got, cw, vp.x - 30, vp.y + vp.h / 2);
    CHECK(redOf(barPx) <= greenOf(barPx) && blueOf(barPx) <= greenOf(barPx));   // the glow is the green too (it is made from the picture)
    for (app::Background kind : {app::Background::CrtBezel, app::Background::Desktop}) {   // the frames are drawn as they are; the picture inside is the green one
        w.setBackground(kind);
        CHECK(w.captureFrame(got, cw, ch));
        vp = w.renderInfo().viewport;
        std::size_t offHue = 0;
        for (int y = 0; y < vp.h; y += 3)
            for (int x = 0; x < vp.w; x += 3) {
                const std::uint32_t p = at(got, cw, vp.x + x, vp.y + y);
                offHue += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p));
            }
        CHECK(offHue == 0);
    }
}

TEST(colour_mode_is_changed_from_the_pause_menu_kept_in_the_settings_and_restored) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    const auto dir = scratchDir("colourmode");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        if (haveFont) w.setMenuFont(rom);
        w.attachSettings(&store, start);
        CHECK(w.colourMode() == ColourMode::Original);
        const HWND h = w.hwnd();
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Graphics Settings
        for (int i = 0; i < 5; ++i) SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);   // Colour Mode
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);
        CHECK(w.colourMode() == ColourMode::NativeMono && w.menuOpen());
        CHECK(store.load().colourMode == ColourMode::NativeMono);   // written at once
        SendMessageW(h, WM_KEYDOWN, VK_LEFT, 1);
        CHECK(w.colourMode() == ColourMode::Original && store.load().colourMode == ColourMode::Original);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);   // Enter = next
        CHECK(w.colourMode() == ColourMode::NativeMono);
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(4).x, graphicsItem(4).y));   // a click: next (round to colour)
        CHECK(w.colourMode() == ColourMode::Original);
        SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, clientPos(h, graphicsItem(4).x, graphicsItem(4).y));
        CHECK(w.colourMode() == ColourMode::NativeMono);
    }
    CHECK(store.load().colourMode == ColourMode::NativeMono);
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, store.load());
        CHECK(w.colourMode() == ColourMode::NativeMono);   // the next start
    }
    // the menu entry shows the choice
    if (haveFont) {
        PauseMenu m;
        m.show();
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Down);
        m.key(PauseMenu::Key::Select);
        PauseMenu::View original, mono;
        mono.colourMode = ColourMode::NativeMono;
        std::vector<std::uint8_t> a, b;
        m.render(rom, original, a);
        m.render(rom, mono, b);
        int rows = 0, elsewhere = 0;
        for (int y = 0; y < 192; ++y) {
            bool differs = false;
            for (int x = 0; x < 280; ++x) differs |= a[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)] != b[static_cast<std::size_t>(y) * 280 + static_cast<std::size_t>(x)];
            if (differs) {
                ++rows;
                if (y < 12 * 8 || y >= 13 * 8) ++elsewhere;   // the Colour Mode entry is text row 12
            }
        }
        CHECK(rows > 0 && elsewhere == 0);
    }
    std::filesystem::remove_all(dir);
}

TEST(colour_mode_changes_while_the_game_runs_leave_the_game_and_its_clock_untouched) {
    if (testfw::config().image.empty()) {
        std::printf("    SKIPPED (needs --image)\n");
        return;
    }
    datapack::Pack pack;
    CHECK(flowtest::loadPack(pack));
    constexpr int kTicks = 150000;
    struct Result { std::vector<std::uint8_t> page; unsigned score = 0, level = 0; int changes = 0; };
    const auto run = [&](bool disturb) {
        Result res;
        core::GameDriver drv;
        CHECK(drv.init(pack) && drv.newGame());
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        std::atomic<bool> done{false};
        std::thread worker([&] {
            for (int t = 0; t < kTicks; ++t) {
                drv.tick();
                if (t % 3 == 0) w.setPage(drv.page());
                if (t % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            done = true;
        });
        while (!done) {
            if (disturb) {
                w.cycleColourMode(1);
                std::vector<std::uint32_t> shot;
                int cw = 0, ch = 0;
                w.captureFrame(shot, cw, ch);   // the monochrome picture is made from the running game's pages
                ++res.changes;
            }
            pump(5);
        }
        worker.join();
        for (std::size_t i = 0; i < hires::kPageBytes; ++i) res.page.push_back(drv.page().byte(i));
        res.score = drv.core().state().zp(0x52);
        res.level = drv.core().state().level();
        return res;
    };
    const Result plain = run(false);
    const Result disturbed = run(true);
    std::printf("    %d ticks; %d colour mode changes (each drawing a picture) while it ran; page equal %d\n", kTicks, disturbed.changes, plain.page == disturbed.page);
    CHECK(disturbed.changes >= 6);
    CHECK(plain.page == disturbed.page && plain.score == disturbed.score && plain.level == disturbed.level);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    core::CycleClock clock;
    const std::int64_t t0 = core::nowNanoseconds();
    clock.start(t0);
    std::atomic<bool> done{false};
    std::int64_t handed = 0, endNs = 0;
    std::thread worker([&] {
        while (core::nowNanoseconds() - t0 < 800'000'000) {
            handed += clock.cyclesDue(core::nowNanoseconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        endNs = core::nowNanoseconds();
        handed += clock.cyclesDue(endNs);
        done = true;
    });
    int changes = 0;
    while (!done) {
        w.cycleColourMode(1);
        ++changes;
        pump(10);
    }
    worker.join();
    const std::int64_t exact = clock.cyclesIn(endNs - t0);
    std::printf("    %d colour mode changes in 0.8 s; cycles handed out %lld, exact %lld, skipped %lld\n", changes, static_cast<long long>(handed), static_cast<long long>(exact), static_cast<long long>(clock.skipped()));
    CHECK(changes >= 10);
    CHECK(handed == exact && clock.skipped() == 0);
}

// ---- TASK-034-8 addition: the Apple II desktop follows Native Black & White ----
TEST(desktop_art_in_native_black_and_white_is_the_phosphors_green_and_the_bezel_keeps_its_plastic) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    const auto build = [&](Background kind, bool mono) {
        Art a;
        a.w = 1920;
        a.h = 1080;
        a.vp = app::computeViewportFor(kind, a.w, a.h);
        app::ArtInput in;
        in.kind = kind;
        in.width = a.w;
        in.height = a.h;
        in.viewport = a.vp;
        in.font = haveFont ? &rom : nullptr;
        in.monochrome = mono;
        CHECK(app::renderBackgroundArt(in, a.px));
        return a;
    };
    const Art colour = build(Background::Desktop, false), mono = build(Background::Desktop, true);
    std::size_t offHue = 0, differs = 0, colourful = 0;
    for (std::size_t i = 0; i < mono.px.size(); ++i) {
        const std::uint32_t p = mono.px[i], c = colour.px[i];
        offHue += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p) && redOf(p) * 3 <= greenOf(p) + 2);
        differs += p != c;
        colourful += !(redOf(c) == greenOf(c) && greenOf(c) == blueOf(c));
    }
    std::printf("    desktop art: %zu of %zu pixels are not a shade of the phosphor's green in Native Black & White (colour version: %zu coloured pixels)\n", offHue, mono.px.size(), colourful);
    CHECK(offHue == 0 && colourful > mono.px.size() / 2);   // the colour desktop is blue-grey; the mono one is green only
    CHECK(differs > mono.px.size() / 2);
    // the same structure: where the colour version is bright the mono one is bright, where dark, dark (the menu bar, the window's paper, the black outline, the pattern in between)
    const int bar = 2, paperX = mono.vp.x - 2 * mono.vp.scale, paperY = mono.vp.y + mono.vp.h / 2;
    CHECK(greenOf(mono.at(100, bar)) > 230 && greenOf(mono.at(paperX, paperY)) > 230);   // the menu bar and the window's frame: full green
    const int pattern = greenOf(mono.at(5, 1000));
    CHECK(pattern > 60 && pattern < 200);                                                  // the desktop pattern: a mid green
    CHECK(mono.at(mono.vp.x, mono.vp.y) == 0xFF000000u);                                   // under the picture: still never shown
    if (haveFont) {   // the menu words and the title are dark on the bright bar
        int dark = 0;
        for (int x = 0; x < 400; ++x) dark += greenOf(mono.at(x, 14)) < 60;
        CHECK(dark > 20);
    }
    // the bezel is a physical monitor: its plastic stays beige in Native Black & White
    const Art bezelColour = build(Background::CrtBezel, false), bezelMono = build(Background::CrtBezel, true);
    CHECK(bezelColour.px == bezelMono.px);
}

TEST(desktop_in_the_window_follows_native_black_and_white_everywhere_and_the_game_picture_is_unchanged_by_it) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    if (haveFont) w.setMenuFont(rom);
    const hires::Page page = busyPage();
    w.setPage(page);
    setClient(w.hwnd(), 1920, 1080);
    pump(40);
    w.setBackground(Background::Desktop);
    std::vector<std::uint32_t> colourShot, monoShot, backShot;
    int cw = 0, ch = 0;
    CHECK(w.captureFrame(colourShot, cw, ch));
    w.setColourMode(ColourMode::NativeMono);
    CHECK(w.captureFrame(monoShot, cw, ch));
    // the whole window (the desktop, the menu bar, the window frame and the picture) is the one green
    std::size_t offHue = 0, lit = 0;
    for (int y = 0; y < ch; y += 2)
        for (int x = 0; x < cw; x += 2) {
            const std::uint32_t p = at(monoShot, cw, x, y);
            offHue += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p));
            lit += greenOf(p) > 0;
        }
    std::printf("    desktop + Native Black & White: %zu sampled pixels of the whole window are not green (lit: %zu)\n", offHue, lit);
    CHECK(offHue == 0 && lit > 100000);
    // the picture inside is the dot picture (scale 4: two screen pixels per position), exactly
    const app::Viewport vp = w.renderInfo().viewport;
    CHECK(vp.scale == 4);
    std::vector<std::uint8_t> dots(static_cast<std::size_t>(video::kDotsW) * video::kDotsH), level(dots.size());
    video::hiresDots(page, dots);
    video::levelsFromDots(dots, level);
    std::size_t bad = 0;
    for (int y = 0; y < vp.h; ++y)
        for (int x = 0; x < vp.w; ++x) bad += at(monoShot, cw, vp.x + x, vp.y + y) != (video::phosphorArgb(level[static_cast<std::size_t>(y / 4) * 560 + static_cast<std::size_t>(x / 2)]) & 0xFFFFFF);
    CHECK(bad == 0);
    // with the desktop window moved, the frame (in green) moves with it
    dragBy(w.hwnd(), vp.x + vp.w / 2, vp.y - 6 * vp.scale, 80, 30);
    CHECK(w.captureFrame(monoShot, cw, ch));
    const app::Viewport moved = w.renderInfo().viewport;
    CHECK(moved.x == vp.x + 80 && moved.y == vp.y + 30);
    offHue = 0;
    for (int y = 0; y < ch; y += 3)
        for (int x = 0; x < cw; x += 3) {
            const std::uint32_t p = at(monoShot, cw, x, y);
            offHue += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p));
        }
    CHECK(offHue == 0);
    // back to Original Colour: the colour desktop again (blue-grey), exactly as before
    w.setDesktopState(FrameState{});
    w.setColourMode(ColourMode::Original);
    CHECK(w.captureFrame(backShot, cw, ch) && backShot == colourShot);
    // the bezel stays plastic in Native Black & White; only the picture is green
    w.setBackground(Background::CrtBezel);
    w.setColourMode(ColourMode::NativeMono);
    CHECK(w.captureFrame(monoShot, cw, ch));
    const app::Viewport bv = w.renderInfo().viewport;
    const std::uint32_t plastic = at(monoShot, cw, bv.x - 9 * bv.scale, bv.y + bv.h / 2);
    CHECK(redOf(plastic) > blueOf(plastic) + 8 && redOf(plastic) > 120);   // warm beige, not green
}

// ---------------------------------------------------------------- TASK-034-9: the CRT filter

#include "../src/app/crtfilter.h"
#include "../src/app/d3drenderer.h"

namespace {

using app::CrtFilter;
using app::CrtOption;

// a picture with everything the filter acts on: lone dots, bars, a white block, colour bands, a dark-to-light ramp
std::vector<std::uint32_t> crtTestPicture(int texW) {
    std::vector<std::uint32_t> p(static_cast<std::size_t>(texW) * 192, 0xFF000000u);
    const int k = texW / 280;   // dot positions per game pixel
    const auto put = [&](int x, int y, std::uint32_t c) {
        for (int i = 0; i < k; ++i) p[static_cast<std::size_t>(y) * static_cast<std::size_t>(texW) + static_cast<std::size_t>(x * k + i)] = c;
    };
    for (int y = 20; y < 60; ++y)
        for (int x = 30; x < 70; ++x) put(x, y, 0xFFFFFFFFu);
    for (int y = 70; y < 90; ++y)
        for (int x = 20; x < 260; ++x) put(x, y, (x / 20) % 2 ? 0xFF2020FFu : 0xFFFF8000u);
    for (int y = 100; y < 110; ++y)
        for (int x = 20; x < 260; x += 2) put(x, y, 0xFF20FF20u);   // dotted line
    put(140, 130, 0xFFFFFFFFu);                                       // a lone dot
    for (int x = 0; x < 280; ++x)
        for (int y = 150; y < 170; ++y) put(x, y, 0xFF000000u | (static_cast<std::uint32_t>(x * 255 / 279) << 8));
    return p;
}

int maxChannelDiff(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b) {
    int worst = 0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        for (int sh = 0; sh <= 16; sh += 8) worst = (std::max)(worst, std::abs(static_cast<int>((a[i] >> sh) & 0xFF) - static_cast<int>((b[i] >> sh) & 0xFF)));
    return worst;
}

struct CrtRig {
    HWND hwnd = nullptr;
    app::D3dRenderer r;
    int w = 0, h = 0, scale = 1;
    explicit CrtRig(int scaleIn) : w(280 * scaleIn), h(192 * scaleIn), scale(scaleIn) {
        hwnd = CreateWindowExW(0, L"STATIC", L"crt", WS_POPUP, 0, 0, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (hwnd && !r.init(hwnd)) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        if (hwnd) r.resize(w, h);
    }
    ~CrtRig() {
        if (hwnd) DestroyWindow(hwnd);
    }
    bool shot(const std::vector<std::uint32_t>& pic, bool mono, const CrtFilter* f, std::vector<std::uint32_t>& out) {
        std::vector<std::uint32_t> p280(280 * 192, 0xFF000000u);
        if (!mono) p280 = pic;
        app::Viewport vp;
        vp.w = w;
        vp.h = h;
        vp.scale = scale;
        int cw = 0, ch = 0;
        return r.draw(p280.data(), vp, app::D3dRenderer::BackgroundFrame{}, mono ? pic.data() : nullptr, f) && r.readBack(out, cw, ch) && cw == w && ch == h;
    }
};

}  // namespace

TEST(crt_options_have_several_degrees_each_and_presets_and_the_settings_file) {
    for (int i = 0; i < app::kCrtOptionCount; ++i) {
        const CrtOption o = static_cast<CrtOption>(i);
        CHECK(app::crtLevelCount(o) >= 4);   // at least three degrees to choose besides off / normal
        CrtFilter f;
        for (int l = 0; l < app::crtLevelCount(o); ++l) {
            app::crtSet(f, o, l);
            CHECK(app::crtGet(f, o) == l && !app::crtLevelLabel(o, l).empty());
        }
        app::crtSet(f, o, 99);
        CHECK(app::crtGet(f, o) == app::crtLevelCount(o) - 1);   // clamped
        app::crtSet(f, o, 0);
        for (int k = 0; k < app::crtLevelCount(o); ++k) app::crtStep(f, o, 1);
        CHECK(app::crtGet(f, o) == 0);   // wraps round
        app::crtStep(f, o, -1);
        CHECK(app::crtGet(f, o) == app::crtLevelCount(o) - 1);
    }
    const app::CrtParams a = app::crtParams(CrtFilter{});
    CHECK(a.scan == 0 && a.sigma == 0 && a.tau == 0 && a.glow == 0 && a.blend == 0 && a.curv == 0 && a.gain == 1.0f && a.offset == 0);   // the defaults do nothing
    // each effect gets stronger with its degree
    for (int i = 0; i < 7; ++i) {
        const CrtOption o = static_cast<CrtOption>(i);
        float prev = -1;
        for (int l = 0; l < 4; ++l) {
            CrtFilter f;
            app::crtSet(f, o, l);
            const app::CrtParams q = app::crtParams(f);
            const float v = o == CrtOption::Scanlines ? q.scan : o == CrtOption::Softness ? q.sigma : o == CrtOption::Transition ? q.tau : o == CrtOption::Glow ? q.glow : o == CrtOption::Blend ? q.blend : o == CrtOption::Curvature ? q.curv : app::crtAfterglowDecay(l);
            CHECK(v > prev);
            prev = v;
        }
    }
    // presets
    CHECK(app::crtPresetOf(CrtFilter{}) == app::CrtPreset::Off && app::crtPresetFilter(app::CrtPreset::Off).neutral());
    CHECK(app::crtPresetOf(app::crtPresetFilter(app::CrtPreset::Subtle)) == app::CrtPreset::Subtle && app::crtPresetOf(app::crtPresetFilter(app::CrtPreset::Classic)) == app::CrtPreset::Classic);
    CrtFilter custom = app::crtPresetFilter(app::CrtPreset::Subtle);
    custom.curvature = 2;
    CHECK(app::crtPresetOf(custom) == app::CrtPreset::Custom && app::crtNextPreset(app::CrtPreset::Custom, 1) == app::CrtPreset::Off);
    CHECK(app::crtNextPreset(app::CrtPreset::Off, 1) == app::CrtPreset::Subtle && app::crtNextPreset(app::CrtPreset::Classic, 1) == app::CrtPreset::Off && app::crtNextPreset(app::CrtPreset::Off, -1) == app::CrtPreset::Classic);
    CHECK(!app::crtPresetFilter(app::CrtPreset::Classic).neutral() && app::crtPresetFilter(app::CrtPreset::Classic).curvature == 0 && app::crtPresetFilter(app::CrtPreset::Classic).afterglow == 0);   // the presets do not move pixels or smear in time
    // the settings file: every option round-trips; bad values and unknown words fall back
    Settings s;
    for (int i = 0; i < app::kCrtOptionCount; ++i) app::crtSet(s.crt, static_cast<CrtOption>(i), 1 + i % 3);
    CHECK(SettingsStore::parse(SettingsStore::format(s)).crt == s.crt);
    CHECK(SettingsStore::parse("").crt.neutral());
    const Settings bad = SettingsStore::parse("crt_scanlines=9\ncrt_softness=sharp\ncrt_glow=2\ncrt_brightness=4\ncrt_contrast=5\n");
    CHECK(bad.crt.scanlines == 0 && bad.crt.softness == 0 && bad.crt.glow == 2 && bad.crt.brightness == 4 && bad.crt.contrast == 2);
}

TEST(crt_filter_off_leaves_the_picture_exactly_and_the_shader_with_nothing_to_do_gives_the_same) {
    CrtRig rig(3);
    CHECK(rig.hwnd != nullptr);
    if (!rig.hwnd) return;
    const std::vector<std::uint32_t> pic = crtTestPicture(280);
    std::vector<std::uint32_t> plain, off, forced;
    CHECK(rig.shot(pic, false, nullptr, plain));
    const CrtFilter none;
    CHECK(rig.shot(pic, false, &none, off));
    CHECK(plain == off);   // all options off: the very same bytes
    rig.r.forceCrtShader(true);
    CHECK(rig.shot(pic, false, &none, forced));
    rig.r.forceCrtShader(false);
    std::printf("    CRT shader with every option neutral vs the plain picture: biggest difference %d of 255\n", maxChannelDiff(plain, forced));
    CHECK(maxChannelDiff(plain, forced) == 0);   // and the filter shader itself adds nothing when nothing is chosen
    // the same for the monochrome picture
    const std::vector<std::uint32_t> mono = crtTestPicture(560);
    CHECK(rig.shot(mono, true, nullptr, plain));
    rig.r.forceCrtShader(true);
    CHECK(rig.shot(mono, true, &none, forced));
    rig.r.forceCrtShader(false);
    CHECK(maxChannelDiff(plain, forced) == 0);
}

TEST(crt_shader_on_the_gpu_matches_the_cpu_model_for_every_option_and_degree_at_several_scales_in_both_colour_modes) {
    for (int scale : {1, 2, 3, 4}) {
        CrtRig rig(scale);
        CHECK(rig.hwnd != nullptr);
        if (!rig.hwnd) return;
        for (bool mono : {false, true}) {
            const int texW = mono ? 560 : 280;
            const std::vector<std::uint32_t> pic = crtTestPicture(texW);
            std::vector<CrtFilter> cases;
            for (int i = 0; i < app::kCrtOptionCount; ++i) {
                if (static_cast<CrtOption>(i) == CrtOption::Afterglow) continue;   // (the afterglow works on the picture before the shader)
                for (int l = 0; l < app::crtLevelCount(static_cast<CrtOption>(i)); ++l) {
                    CrtFilter f;
                    app::crtSet(f, static_cast<CrtOption>(i), l);
                    if (!f.shaderNeutral()) cases.push_back(f);
                }
            }
            cases.push_back(app::crtPresetFilter(app::CrtPreset::Classic));
            CrtFilter all;
            for (int i = 0; i < app::kCrtOptionCount; ++i) app::crtSet(all, static_cast<CrtOption>(i), 2);
            cases.push_back(all);
            int worst = 0;
            for (const CrtFilter& f : cases) {
                std::vector<std::uint32_t> gpu, cpu;
                CHECK(rig.shot(pic, mono, &f, gpu));
                app::renderCrt(f, pic.data(), texW, rig.w, rig.h, rig.scale, cpu);
                const int d = maxChannelDiff(gpu, cpu);
                worst = (std::max)(worst, d);
                // a few pixels may pick the neighbouring source dot when a sample lands within rounding distance of a dot boundary (curvature puts samples anywhere): allow at most 0.05 %
                std::size_t outliers = 0;
                for (std::size_t i = 0; i < gpu.size(); ++i) outliers += maxChannelDiff({gpu[i]}, {cpu[i]}) > 4;
                CHECK(outliers * 2000 <= gpu.size());
                if (f.curvature == 0) CHECK(d <= 4);   // without curvature the samples are on a regular grid: every pixel agrees
            }
            std::printf("    scale %d, %s: %zu filter settings, GPU vs CPU model: biggest difference %d of 255\n", scale, mono ? "Native Black & White" : "Original Colour", cases.size(), worst);
        }
    }
}

TEST(crt_effects_do_what_they_say_scanlines_softness_transition_glow_blend_curvature_brightness_contrast) {
    const std::vector<std::uint32_t> pic = crtTestPicture(280);
    const int S = 4, W = 280 * S, H = 192 * S;
    const auto run = [&](const CrtFilter& f, std::vector<std::uint32_t>& out) { app::renderCrt(f, pic.data(), 280, W, H, S, out); };
    const auto px = [&](const std::vector<std::uint32_t>& v, int gx, int gy, int sub) { return v[static_cast<std::size_t>(gy * S + sub) * static_cast<std::size_t>(W) + static_cast<std::size_t>(gx * S + S / 2)]; };
    const auto lum = [](std::uint32_t p) { return static_cast<int>((p >> 8) & 0xFF); };
    std::vector<std::uint32_t> base, v;
    run(CrtFilter{}, base);
    // scanlines: the middle of a picture line stays, the edge of the line darkens, more with each degree; black stays black
    int prevGap = 256;
    for (int l = 1; l <= 3; ++l) {
        CrtFilter f;
        f.scanlines = static_cast<std::uint8_t>(l);
        run(f, v);
        const int mid = lum(px(v, 50, 40, S / 2)), edge = lum(px(v, 50, 40, 0));
        std::printf("    scanlines %d: line middle %d, line edge %d (picture 255)\n", l, mid, edge);
        CHECK(mid >= 235 && edge < prevGap && edge < mid);
        prevGap = edge;
        CHECK(lum(px(v, 150, 5, 0)) == 0);
    }
    // softness: a lone dot spreads sideways, more with each degree; the inside of a solid area stays full
    int prevSide = 0;
    for (int l = 1; l <= 3; ++l) {
        CrtFilter f;
        f.softness = static_cast<std::uint8_t>(l);
        run(f, v);
        const int side = lum(px(v, 141, 130, S / 2)) + lum(px(v, 139, 130, S / 2));
        std::printf("    softness %d: next to a lone dot %d (dot itself %d)\n", l, side, lum(px(v, 140, 130, S / 2)));
        CHECK(side > prevSide && lum(px(v, 140, 130, S / 2)) < 255);
        prevSide = side;
        CHECK(lum(px(v, 50, 40, S / 2)) >= 254);
    }
    // transition: the light trails to the RIGHT of a dot only
    for (int l = 1; l <= 3; ++l) {
        CrtFilter f;
        f.transition = static_cast<std::uint8_t>(l);
        run(f, v);
        CHECK(lum(px(v, 141, 130, S / 2)) > 4 && lum(px(v, 139, 130, S / 2)) == 0);
    }
    // glow: light appears around a bright area, more with each degree; far away stays black
    int prevGlow = 0;
    for (int l = 1; l <= 3; ++l) {
        CrtFilter f;
        f.glow = static_cast<std::uint8_t>(l);
        run(f, v);
        const int nearLight = lum(px(v, 71, 40, S / 2));
        CHECK(nearLight > prevGlow && lum(px(v, 130, 5, S / 2)) == 0);
        prevGlow = nearLight;
    }
    // colour blend: the colour at the edge of a band changes (it bleeds into the neighbour)
    {
        CrtFilter f;
        f.blend = 3;
        run(f, v);
        CHECK(px(base, 39, 80, S / 2) != px(v, 39, 80, S / 2));
    }
    // curvature: the centre is the same picture, the corners go dark
    for (int l = 1; l <= 3; ++l) {
        CrtFilter f;
        f.curvature = static_cast<std::uint8_t>(l);
        run(f, v);
        const std::size_t mid = static_cast<std::size_t>(H / 2) * static_cast<std::size_t>(W) + static_cast<std::size_t>(W / 2);
        CHECK(v[mid] == base[mid]);
        CHECK((v[0] & 0xFFFFFF) == 0 && (v[static_cast<std::size_t>(W - 1)] & 0xFFFFFF) == 0);
    }
    // brightness lifts the black level, contrast scales the white level, both by degrees
    int prevBlack = -1, prevWhite = -1;
    for (int l = 0; l < 5; ++l) {
        CrtFilter f;
        f.brightness = static_cast<std::uint8_t>(l);
        run(f, v);
        const int black = lum(px(v, 150, 5, S / 2));
        CHECK(black >= prevBlack);
        prevBlack = black;
        CrtFilter g;
        g.contrast = static_cast<std::uint8_t>(l);
        run(g, v);
        const int white = lum(px(v, 50, 40, S / 2));
        CHECK(white >= prevWhite && lum(px(v, 150, 5, S / 2)) == 0);
        prevWhite = white;
    }
    CHECK(prevBlack > 0 && prevWhite == 255);
}

TEST(crt_afterglow_keeps_a_fading_trail_per_channel_and_stops_when_it_is_gone) {
    std::vector<std::uint32_t> prev;
    std::vector<std::uint32_t> pic(4, 0xFF000000u);
    pic[0] = 0xFFFF8040u;
    CHECK(!app::applyAfterglow(prev, pic.data(), pic.size(), 0.55f));   // a new bright picture: nothing trails yet
    CHECK(pic[0] == 0xFFFF8040u);
    int steps = 0, last = 256;
    bool monotone = true;
    for (; steps < 100; ++steps) {
        std::vector<std::uint32_t> dark(4, 0xFF000000u);
        const bool trail = app::applyAfterglow(prev, dark.data(), dark.size(), 0.55f);
        const int r = static_cast<int>((dark[0] >> 16) & 0xFF);
        monotone = monotone && r < last;
        last = r;
        CHECK(dark[1] == 0xFF000000u);   // other pixels untouched
        if (!trail) break;
    }
    CHECK(monotone && steps > 2 && steps < 30);   // it takes a few pictures to fade, and it does end
    std::vector<std::uint32_t> a(1, 0xFF808080u), b(1, 0xFF804020u);
    prev.assign(1, 0xFF000000u);
    app::applyAfterglow(prev, a.data(), 1, 0.5f);
    app::applyAfterglow(prev, b.data(), 1, 0.5f);
    CHECK(b[0] == 0xFF804040u);   // red equal, green max(0x40, 0x80/2 = 0x40), blue max(0x20, 0x40)
    CHECK(app::crtAfterglowDecay(1) < app::crtAfterglowDecay(2) && app::crtAfterglowDecay(2) < app::crtAfterglowDecay(3));
}

TEST(crt_filter_is_set_from_the_pause_menu_kept_in_the_settings_and_restored_and_shows_in_the_window) {
    core::CharacterRom rom;
    const bool haveFont = loadFont(rom);
    const auto dir = scratchDir("crtfilter");
    SettingsStore store((dir / "settings.ini").wstring());
    Settings start;
    start.displayMode = DisplayMode::Windowed;
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        if (haveFont) w.setMenuFont(rom);
        w.attachSettings(&store, start);
        CHECK(w.crt().neutral());
        const HWND h = w.hwnd();
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);                              // Graphics Settings
        for (int i = 0; i < 6; ++i) SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);   // CRT Filter
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);                               // the quick preset: Subtle
        CHECK(app::crtPresetOf(w.crt()) == app::CrtPreset::Subtle && store.load().crt == w.crt());
        SendMessageW(h, WM_KEYDOWN, VK_LEFT, 1);
        CHECK(w.crt().neutral());
        SendMessageW(h, WM_KEYDOWN, VK_RETURN, 1);                              // the CRT page
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);                                // Scanlines
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);
        CHECK(w.crt().scanlines == 2 && w.menuOpen());
        SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);                                // Softness
        SendMessageW(h, WM_KEYDOWN, VK_LEFT, 1);                                // round the other way: High
        CHECK(w.crt().softness == 3 && store.load().crt == w.crt());
        for (int i = 0; i < 7; ++i) SendMessageW(h, WM_KEYDOWN, VK_DOWN, 1);   // Contrast
        SendMessageW(h, WM_KEYDOWN, VK_RIGHT, 1);
        CHECK(w.crt().contrast == 3 && w.crt().brightness == 2);
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 1);
        CHECK(!w.menuOpen());
    }
    {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok()) return;
        w.attachSettings(&store, store.load());
        CHECK(w.crt().scanlines == 2 && w.crt().softness == 3 && w.crt().contrast == 3);   // the next start
        CrtFilter f = w.crt();
        f.curvature = 1;
        w.setCrt(f);
        CHECK(store.load().crt.curvature == 1);
    }
    // it shows in the window, and in Native Black & White the picture stays green
    for (ColourMode mode : {ColourMode::Original, ColourMode::NativeMono}) {
        GameWindow w(GameWindowOptions{3, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        setClient(w.hwnd(), 1120, 768);
        pump(30);
        w.setColourMode(mode);
        w.setPage(busyPage());
        std::vector<std::uint32_t> before, after;
        int cw = 0, ch = 0;
        CHECK(w.captureFrame(before, cw, ch));
        w.setCrt(app::crtPresetFilter(app::CrtPreset::Classic));
        CHECK(w.captureFrame(after, cw, ch));
        CHECK(before != after);
        const app::Viewport vp = w.renderInfo().viewport;
        std::size_t offHue = 0, lit = 0;
        for (int y = 0; y < vp.h; y += 2)
            for (int x = 0; x < vp.w; x += 2) {
                const std::uint32_t p = at(after, cw, vp.x + x, vp.y + y);
                lit += greenOf(p) > 40;
                offHue += !(redOf(p) <= greenOf(p) && blueOf(p) <= greenOf(p));
            }
        CHECK(lit > 100);
        if (mode == ColourMode::NativeMono) CHECK(offHue == 0);
    }
}

// ---------------------------------------------------------------- TASK-034-11: the FPS setting

#include "../src/app/fpsmode.h"
#include "../src/app/precisesleep.h"

TEST(fps_modes_have_words_periods_and_settings_and_the_native_period_is_the_apple_ii_video_frame) {
    using app::FpsMode;
    CHECK(app::kFpsModeCount == 6);
    for (int i = 0; i < app::kFpsModeCount; ++i) {
        const FpsMode m = static_cast<FpsMode>(i);
        FpsMode back;
        CHECK(app::parseFpsMode(app::fpsModeKey(m), back) && back == m);
        CHECK(app::nextFpsMode(app::nextFpsMode(m, 1), -1) == m);
    }
    // the FPS setting was removed (only Native is left): the settings file neither writes nor reads it
    CHECK(SettingsStore::format(Settings{}).find("fps") == std::string::npos);
    CHECK(app::nextFpsMode(FpsMode::Unlocked, 1) == FpsMode::Native && app::nextFpsMode(FpsMode::Native, -1) == FpsMode::Unlocked);
    CHECK(Settings{}.fps == FpsMode::Native && SettingsStore::parse("fps=7\n").fps == FpsMode::Native && SettingsStore::parse("fps=Unlocked\n").fps == FpsMode::Native && SettingsStore::parse("fps=60\n").fps == FpsMode::Native);
    // Native: one video frame of 262 lines x 65 cycles = 17,030 cycles of the game's 1,022,727 Hz clock
    const double nativeMs = static_cast<double>(app::fpsPeriodNs(FpsMode::Native)) / 1e6;
    std::printf("    Native period %.4f ms = %.3f pictures a second\n", nativeMs, 1000.0 / nativeMs);
    CHECK(app::kNativeFrameCycles == 17030 && nativeMs > 16.65 && nativeMs < 16.66);
    CHECK(std::abs(static_cast<double>(app::fpsPeriodNs(FpsMode::Fps30)) / 1e6 - 33.333) < 0.01 && std::abs(static_cast<double>(app::fpsPeriodNs(FpsMode::Fps60)) / 1e6 - 16.667) < 0.01);
    CHECK(std::abs(static_cast<double>(app::fpsPeriodNs(FpsMode::Fps120)) / 1e6 - 8.333) < 0.01 && std::abs(static_cast<double>(app::fpsPeriodNs(FpsMode::Fps144)) / 1e6 - 6.944) < 0.01);
    CHECK(app::fpsPeriodNs(FpsMode::Unlocked) == 0);
}

TEST(precise_sleep_wakes_when_asked_unlike_the_ordinary_sleep) {
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    double worst = 0, sum = 0;
    for (int i = 0; i < 50; ++i) {
        QueryPerformanceCounter(&a);
        app::preciseSleepMs(2);
        QueryPerformanceCounter(&b);
        const double ms = 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart);
        worst = (std::max)(worst, ms);
        sum += ms;
    }
    std::printf("    a 2 ms precise sleep: mean %.2f ms, worst %.2f ms\n", sum / 50, worst);
    CHECK(sum / 50 < 4.0);   // (the ordinary sleep_for(2 ms) takes 15.6 ms on this Windows)
}

namespace {

struct PacedRun {
    GameWindow::FrameStats stats;
    bool ok = false;
};

// Runs the window's paced loop for `ms` while another thread publishes a new picture every millisecond (more pictures than any frame rate asks for).
PacedRun pacedRun(app::FpsMode mode, int ms) {
    PacedRun r;
    GameWindow w(GameWindowOptions{3, true});
    if (!w.ok() || !w.usesDirect3d()) return r;
    w.setFps(mode);
    MSG stale;
    while (PeekMessageW(&stale, nullptr, 0, 0, PM_REMOVE)) {   // (the windows of earlier tests left their quit messages in this thread's queue: WM_QUIT comes out last, and is thrown away)
        if (stale.message == WM_QUIT) continue;
        TranslateMessage(&stale);
        DispatchMessageW(&stale);
    }
    std::atomic<bool> stop{false};
    std::thread feeder([&] {
        const hires::Page page = busyPage();
        while (!stop.load()) {
            w.setPage(page);
            if (mode == app::FpsMode::Unlocked) Sleep(0);   // as many new pictures as the window can take
            else app::preciseSleepMs(1);   // (an ordinary Sleep(1) lasts 15.6 ms here: only 64 new pictures a second)
        }
    });
    const HWND h = w.hwnd();
    std::thread closer([&] {
        Sleep(300);   // let the window settle, then count
        w.resetFrameStats();
        Sleep(static_cast<DWORD>(ms));
        stop = true;
        PostMessageW(h, WM_CLOSE, 0, 0);
    });
    const DWORD t0 = GetTickCount();
    const int code = w.run();
    std::printf("    (run() returned %d after %lu ms)\n", code, static_cast<unsigned long>(GetTickCount() - t0));
    closer.join();
    feeder.join();
    r.stats = w.frameStats();
    r.ok = true;
    return r;
}

}  // namespace

TEST(fps_setting_paces_the_pictures_on_a_fixed_grid_and_unlocked_shows_every_new_picture) {
    using app::FpsMode;
    const int ms = 1500;
    struct Case { FpsMode mode; double rate; };
    const Case cases[] = {{FpsMode::Native, 60.05}, {FpsMode::Fps30, 30}, {FpsMode::Fps60, 60}, {FpsMode::Fps120, 120}, {FpsMode::Fps144, 144}};
    for (const Case& c : cases) {
        const PacedRun r = pacedRun(c.mode, ms);
        CHECK(r.ok);
        if (!r.ok) return;
        const double perSecond = static_cast<double>(r.stats.frames) * 1000.0 / ms;
        std::printf("    %-7s target %.2f: %.1f pictures a second, interval mean %.2f ms, worst %.2f ms, deviation %.2f ms\n", app::fpsModeLabel(c.mode), c.rate, perSecond, r.stats.meanMs, r.stats.maxMs, r.stats.deviationMs);
        CHECK(perSecond > c.rate * 0.93 && perSecond < c.rate * 1.07);   // the rate asked for, not the 64 a second of the old window timer
        CHECK(r.stats.deviationMs < 0.25 * (1000.0 / c.rate));            // steady: the grid does not wander
    }
    const PacedRun u = pacedRun(FpsMode::Unlocked, ms);
    CHECK(u.ok);
    const double uRate = static_cast<double>(u.stats.frames) * 1000.0 / ms;
    std::printf("    UNLOCKED: %.1f pictures a second (the feeder publishes as fast as it can); per picture: drawing %.2f ms, Present %.2f ms\n", uRate, u.stats.drawMs, u.stats.presentMs);
    CHECK(uRate > 200 && u.stats.meanMs < 5.0);   // far above every cap: a picture as soon as there is a new one
}

// ---------------------------------------------------------------- Pacing of the modern FPS modes (pacing.h: no longer reachable from the menu; kept with its tests)

#include "../src/app/pacing.h"

TEST(modern_pacing_is_a_fixed_rule_of_the_game_not_a_measurement_pac_mans_step_takes_the_same_real_time_and_native_is_unchanged) {
    // Native: exactly the old timing for every sound and a range of ticks
    app::SmoothPacer pacer;
    for (int i = 0; i < static_cast<int>(core::SoundId::Count); ++i) {
        const core::SoundId id = static_cast<core::SoundId>(i);
        const bool zero = id == core::SoundId::DotEaten || (id >= core::SoundId::Death1 && id <= core::SoundId::Death6);
        CHECK(app::soundStandStill(false, id) == (zero ? 0 : core::soundFreezeCycles(id)));
    }
    for (std::int64_t tick : {2987, 4870, 9000, 24463})
        for (std::int64_t extra : {0, 4330065, 6043263})
            for (std::int64_t stand : {0, 8990, 179070}) CHECK(app::tickCost(false, pacer, tick, extra, stand) == tick + extra + stand);
    // modern: the ghost-eaten stand-still stays (the points stay on the screen for the sound), the short ones of the energizer, fruit and bonus life go
    CHECK(app::soundStandStill(true, core::SoundId::GhostEaten) == core::soundFreezeCycles(core::SoundId::GhostEaten) && core::soundFreezeCycles(core::SoundId::GhostEaten) > 100000);
    CHECK(app::soundStandStill(true, core::SoundId::Energizer) == 0 && app::soundStandStill(true, core::SoundId::Fruit) == 0 && app::soundStandStill(true, core::SoundId::BonusLife) == 0);
    // NOTHING IS LEARNED: whatever the original's ticks cost (2,987 .. 24,463, a thousand of them), the tick time of a step is the same, and it is the constant at the calm countdown
    app::SmoothPacer fixed;
    fixed.startStep(9, 0);
    CHECK(fixed.duration() == app::kModernTickCycles);
    std::int64_t lo = 1LL << 60, hi = 0;
    for (int i = 0; i < 1000; ++i) {
        const std::int64_t c = (i * 7919) % 21477 + 2987;
        const std::int64_t m = app::tickCost(true, fixed, c, 0, 0);
        lo = (std::min)(lo, m);
        hi = (std::max)(hi, m);
    }
    CHECK(lo == hi && lo == app::kModernTickCycles);
    // THE LOCK: whatever the ghosts add to the countdown (blue: +1 or +2, eyes: -1 or -2) and whatever the meal adds (the penalty and the extra tick), the whole step takes the time of the calm one
    for (unsigned meal : {0u, 1u, 3u, 4u})
        for (int effect : {0, 1, 2, -1, -2}) {
            const unsigned countdown = 9 + static_cast<unsigned>(effect) + meal;
            app::SmoothPacer q;
            q.startStep(countdown, effect);
            const double step = static_cast<double>(countdown) * static_cast<double>(q.duration());
            const double calmStep = static_cast<double>(9 + meal) * static_cast<double>(app::kModernTickCycles);
            CHECK(std::abs(step / calmStep - 1.0) < 0.001 * 4);   // (a tick is a whole number of cycles: well under 0.1 %)
            if (meal == 0 && effect == 2) std::printf("    countdown %u (two blue ghosts): tick %lld cycles, Pac-Man's step %.0f cycles (calm %.0f)\n", countdown, static_cast<long long>(q.duration()), step, calmStep);
        }
    CHECK(11.0 * 4870 / (9.0 * 4870) - 1.0 > 0.2);   // (a fixed tick time: +22 % at a power pill)
    // the long sequences (death, level end) are not smoothed
    CHECK(app::tickCost(true, fixed, 8917, 6043263, 0) == 8917 + 6043263);
}

TEST(the_fps_setting_chooses_the_timing_native_is_the_originals_and_the_modern_modes_the_smoothed_pace) {
    // the game's thread reads the choice from the window (any thread)
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    CHECK(w.fpsForGameThread() == app::FpsMode::Native);
    for (int i = 0; i < app::kFpsModeCount; ++i) {
        w.setFps(static_cast<app::FpsMode>(i));
        CHECK(w.fpsForGameThread() == static_cast<app::FpsMode>(i) && w.fps() == static_cast<app::FpsMode>(i));
    }
    // the settings file has no gameplay-speed key any more (an old file's key is ignored)
    Settings s = SettingsStore::parse("gameplay_speed=steady_fast\nfps=60\n");
    CHECK(s.fps == app::FpsMode::Native);   // (the FPS key is ignored too: only Native is left)
    CHECK(SettingsStore::format(s).find("gameplay_speed") == std::string::npos);
}

// ---------------------------------------------------------------- Smooth motion (motion.h, the sprites of the renderer, the window's history)

#include "../src/app/motion.h"

TEST(actor_track_glides_between_steps_stands_still_and_does_not_glide_across_jumps) {
    using app::ActorTrack;
    constexpr std::int64_t ms = 1'000'000;
    ActorTrack t;
    CHECK(!t.at(0).valid && t.delayNs() == app::kDefaultDelayNs);
    t.add(0, 10, 20, 1);
    t.add(60 * ms, 12, 20, 2);
    t.add(120 * ms, 14, 20, 3);
    t.add(120 * ms, 14, 20, 4);   // the same place again: no new step
    CHECK(t.size() == 3);
    auto at = [&](std::int64_t s) { return t.at(s * ms); };
    CHECK(at(-5).x == 10 && at(-5).seq == 1);                                  // before the first step
    CHECK(at(0).x == 10 && std::fabs(at(30).x - 11.0f) < 1e-4f && at(30).seq == 1);   // half way to the next step at half the time
    CHECK(std::fabs(at(45).x - 11.5f) < 1e-4f && at(60).x == 12 && at(60).seq == 2);   // at the step: there, and the sprite of that step
    CHECK(std::fabs(at(90).x - 13.0f) < 1e-4f && at(120).x == 14 && at(500).x == 14 && at(500).seq == 3);   // after the last: stands there
    // an actor that stood still for a second does not crawl for a second: the glide takes at most kMaxGlideNs before the step
    ActorTrack s;
    s.add(0, 0, 0, 1);
    s.add(1000 * ms, 2, 0, 2);
    CHECK(s.at(500 * ms).x == 0 && s.at(860 * ms).x == 0 && std::fabs(s.at(930 * ms).x - 1.0f) < 1e-3f && s.at(1000 * ms).x == 2);
    // a jump (the tunnel, a new life) is not glided across
    ActorTrack j;
    j.add(0, 2, 90, 1);
    j.add(60 * ms, 270, 90, 2);
    CHECK(j.at(30 * ms).x == 2 && j.at(60 * ms).x == 270);
    // the delay: the longest of the last three intervals and a little more, clamped
    ActorTrack d;
    d.add(0, 0, 0, 1);
    d.add(50 * ms, 2, 0, 2);
    d.add(110 * ms, 4, 0, 3);
    d.add(160 * ms, 6, 0, 4);
    CHECK(d.delayNs() > 60 * ms && d.delayNs() < 80 * ms);
    ActorTrack slow;
    slow.add(0, 0, 0, 1);
    slow.add(1000 * ms, 2, 0, 2);
    CHECK(slow.delayNs() == app::kMaxDelayNs);
    d.trim(100 * ms);
    CHECK(d.size() >= 2 && d.size() <= 3);
}

namespace {

// a picture made by the renderer of a colour background (a pattern) with sprites over it; the expected picture made by hand
struct SpriteCase {
    int scale;
    bool mono;
};

}  // namespace

TEST(renderer_puts_sprites_over_the_background_at_exact_and_in_between_places_at_the_size_of_the_window) {
    for (const SpriteCase c : {SpriteCase{4, false}, SpriteCase{3, false}, SpriteCase{4, true}}) {
        CrtRig rig(c.scale);
        CHECK(rig.hwnd != nullptr);
        if (!rig.hwnd) return;
        const int tw = c.mono ? 560 : 280, per = c.mono ? 2 : 1;
        std::vector<std::uint32_t> bg(static_cast<std::size_t>(tw) * 192);
        for (std::size_t i = 0; i < bg.size(); ++i) bg[i] = 0xFF000000u | static_cast<std::uint32_t>((i * 2654435761u) >> 8 & 0x3F3F3F);   // a busy dark pattern
        // a sprite of 6 x 5 positions: opaque white with a see-through corner
        std::vector<std::uint32_t> spr(static_cast<std::size_t>(6 * per) * 5, 0xFFFFFFFFu);
        spr[0] = 0;
        app::D3dRenderer::SpriteDraw d;
        d.argb = spr.data();
        d.w = 6 * per;
        d.h = 5;
        d.texelsPerPixel = per;
        const int k = c.mono ? (std::max)(2, c.scale) : c.scale;
        for (float fx : {10.0f, 10.4f, 10.25f, 10.7f, 11.0f}) {   // (no place whose edge falls exactly on a pixel centre: that tie is the rasteriser's to break)
            d.x = fx;
            d.y = 20.0f;
            std::vector<app::D3dRenderer::SpriteDraw> list{d};
            std::vector<std::uint32_t> got;
            app::Viewport vp;
            vp.w = rig.w;
            vp.h = rig.h;
            vp.scale = rig.scale;
            int cw = 0, ch = 0;
            std::vector<std::uint32_t> pad(280 * 192, 0xFF000000u);
            CHECK(rig.r.draw(c.mono ? pad.data() : bg.data(), vp, app::D3dRenderer::BackgroundFrame{}, c.mono ? bg.data() : nullptr, nullptr, &list) && rig.r.readBack(got, cw, ch));
            // expected: the background scaled up to the picture size (nearest), the sprite's pixels at the rounded start of its quad
            int bad = 0, spritePixels = 0;
            const int left = static_cast<int>(std::ceil(fx * static_cast<float>(k) - 0.5f)), top = 20 * k;   // (a pixel is in the quad when its centre is at or after the quad's left edge)
            const int swpx = 6 * k, shpx = 5 * k;
            for (int y = 0; y < rig.h; ++y)
                for (int x = 0; x < rig.w; ++x) {
                    std::uint32_t expect = bg[static_cast<std::size_t>(y * 192 / rig.h) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(x * tw / rig.w)];
                    if (k == rig.scale && x >= left && x < left + swpx && y >= top && y < top + shpx) {
                        const int sx = (x - left) * d.w / swpx, sy = (y - top) * d.h / shpx;
                        const std::uint32_t sp = spr[static_cast<std::size_t>(sy) * static_cast<std::size_t>(d.w) + static_cast<std::size_t>(sx)];
                        if (sp != 0) {
                            expect = sp;
                            ++spritePixels;
                        }
                    }
                    bad += (got[static_cast<std::size_t>(y) * static_cast<std::size_t>(rig.w) + static_cast<std::size_t>(x)] & 0xFFFFFF) != (expect & 0xFFFFFF);
                }
            std::printf("    scale %d %s, sprite at x = %.2f: %d wrong pixels of %d (sprite pixels %d)\n", c.scale, c.mono ? "monochrome" : "colour", static_cast<double>(fx), bad, rig.w * rig.h, spritePixels);
            CHECK(bad == 0 && spritePixels > 0);
        }
    }
}

namespace {

// a page with a 5 x 5 block of lit dots at (x, y), all in one byte column pair: the "sprite" of the window tests
void blob(hires::Page& page, int x, int y) {
    for (int dy = 0; dy < 5; ++dy)
        for (int dx = 0; dx < 5; ++dx) hires::plotPixel(page, x + dx, y + dy);
}

int leftmostLit(const std::vector<std::uint32_t>& frame, int cw, const app::Viewport& vp, int gameY) {   // the leftmost lit screen pixel of the row of the picture at game row gameY
    for (int x = 0; x < vp.w; ++x) {
        const std::uint32_t p = frame[static_cast<std::size_t>(vp.y + gameY * vp.scale + vp.scale / 2) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(vp.x + x)] & 0xFFFFFF;
        if (((p >> 8) & 0xFF) > 0x80) return x;   // (lit: white, or the green of the phosphor)
    }
    return -1;
}

}  // namespace

TEST(window_shows_a_gliding_actor_in_the_modern_fps_modes_and_steps_in_native) {
    for (const ColourMode mode : {ColourMode::Original, ColourMode::NativeMono}) {
        GameWindow w(GameWindowOptions{4, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        setClient(w.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w.setColourMode(mode);
        constexpr std::int64_t ms = 1'000'000;
        const std::int64_t t0 = 5'000'000'000LL;   // (a time of our own: the pictures are made for the times we ask)
        hires::Page bg;
        for (int y = 0; y < 192; y += 8) hires::plotPixel(bg, 3, y);   // something in the background
        // Pac-Man's "sprite": a block that moves 2 pixels every 60 ms, 14 steps
        for (int k = 0; k < 14; ++k) {
            hires::Page comp = bg;
            blob(comp, 40 + 2 * k, 80);
            const app::GameWindow::FrameMove mv{0, 40 + 2 * k, 80};
            w.setFrame(comp, bg, std::span<const app::GameWindow::FrameMove>(&mv, 1), true, t0 + k * 60 * ms);
        }
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        const app::Viewport vp = w.renderInfo().viewport;
        // modern mode: asking for times one step apart, in eight equal parts: the block moves in eighths of a step, i.e. a screen pixel at a time, monotonically
        w.setFps(app::FpsMode::Fps144);
        std::vector<int> xs;
        for (int i = 0; i <= 64; ++i) {
            w.setInterpolationClockForTests(t0 + 300 * ms + 72 * ms + i * 60 * ms / 8);   // (72 ms behind: the delay of a 60 ms step)
            CHECK(w.captureFrame(got, cw, ch));
            xs.push_back(leftmostLit(got, cw, vp, 82));
        }
        int distinct = 1, backwards = 0;
        for (std::size_t i = 1; i < xs.size(); ++i) {
            distinct += xs[i] != xs[i - 1];
            backwards += xs[i] < xs[i - 1];
        }
        std::printf("    %s, modern: %zu pictures over 8 steps of 2 pixels: %d different places of the block (%d screen pixels covered), %d backwards\n", mode == ColourMode::NativeMono ? "monochrome" : "colour", xs.size(), distinct, xs.back() - xs.front(), backwards);
        std::printf("    sprites drawn: %zu\n", w.smoothSpriteCount());
        CHECK(w.smoothMotion() && backwards == 0 && distinct >= 55);   // 64 pictures, a new place almost every time (a place a step: 8 pictures per step)
        // Native: the same pictures, the original's: the block only jumps, one place a step
        w.setFps(app::FpsMode::Native);
        std::vector<int> nx;
        for (int i = 0; i <= 64; ++i) {
            w.setInterpolationClockForTests(t0 + 300 * ms + i * 60 * ms / 8);
            CHECK(w.captureFrame(got, cw, ch));
            nx.push_back(leftmostLit(got, cw, vp, 82));
        }
        int nd = 1;
        for (std::size_t i = 1; i < nx.size(); ++i) nd += nx[i] != nx[i - 1];
        CHECK(!w.smoothMotion());
        std::printf("    %s, Native: %d different places over the same time (it shows the newest picture only: nothing moves while the clock runs, as the pictures are the same)\n", mode == ColourMode::NativeMono ? "monochrome" : "colour", nd);
        // at the time of a step the picture is exactly the original's: the block at its place, the same pixels
        w.setFps(app::FpsMode::Fps60);
        w.setInterpolationClockForTests(t0 + 6 * 60 * ms + 72 * ms);   // (the step 6, 72 ms later: the glide to step 7 starts)
        CHECK(w.captureFrame(got, cw, ch));
        std::vector<std::uint32_t> plain;
        hires::Page comp6 = bg;
        blob(comp6, 40 + 2 * 6, 80);
        GameWindow w2(GameWindowOptions{4, true});
        CHECK(w2.ok());
        if (!w2.ok()) return;
        setClient(w2.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w2.setColourMode(mode);
        w2.setPage(comp6);
        int cw2 = 0, ch2 = 0;
        CHECK(w2.captureFrame(plain, cw2, ch2));
        int differs = 0;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) differs += (got[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF) != (plain[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw2) + static_cast<std::size_t>(x)] & 0xFFFFFF);
        std::printf("    at the time of a step the smooth picture differs from the original's page in %d pixels\n", differs);
        CHECK(differs == 0);
    }
}

TEST(an_actor_close_to_another_does_not_carry_the_other_ones_pixels_along) {
    // two actors within the reach of each other's window (14 .. 24 pixels) moving towards each other: each sprite must carry only its own pixels (and the fringe of its own image), not the
    // other actor's, or the other one is seen again where this one glides
    for (const ColourMode mode : {ColourMode::Original, ColourMode::NativeMono}) {
        GameWindow w(GameWindowOptions{4, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        setClient(w.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w.setColourMode(mode);
        constexpr std::int64_t ms = 1'000'000;
        const std::int64_t t0 = 9'000'000'000LL;
        hires::Page bg;
        for (int k = 0; k < 12; ++k) {
            hires::Page page, i1, i2;
            blob(page, 60 + 2 * k, 80);
            blob(page, 90 - 2 * k, 80);
            blob(i1, 60 + 2 * k, 80);
            blob(i2, 90 - 2 * k, 80);
            const app::GameWindow::FrameMove mv[2] = {{1, 60 + 2 * k, 80, i1, i1, true}, {2, 90 - 2 * k, 80, i2, i2, true}};   // (the background is empty: each actor's solo page is its image)
            w.setFrame(page, bg, std::span<const app::GameWindow::FrameMove>(mv, 2), true, t0 + k * 60 * ms);
        }
        w.setFps(app::FpsMode::Fps144);
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        const app::Viewport vp = w.renderInfo().viewport;
        int worst = 0, pictures = 0;
        for (int t = 280; t <= 480; t += 3) {
            w.setInterpolationClockForTests(t0 + t * ms);
            CHECK(w.captureFrame(got, cw, ch));
            // the lit game pixels (a column of the picture counts when its middle row is lit) in the row of the middle of the blocks: two blocks of 5 (or fewer where they overlap)
            int lit = 0;
            for (int gx = 0; gx < 280; ++gx) {
                const std::uint32_t px = got[static_cast<std::size_t>(vp.y + 82 * vp.scale + vp.scale / 2) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(vp.x + gx * vp.scale + vp.scale / 2)] & 0xFFFFFF;
                lit += ((px >> 8) & 0xFF) > 0x80;
            }
            worst = (std::max)(worst, lit);
            ++pictures;
        }
        std::printf("    %s: the most lit pixels in the row over %d pictures: %d (two blocks of 5 dots: at most 10 ... 12 with the fringe of the dots)\n", mode == ColourMode::NativeMono ? "monochrome" : "colour", pictures, worst);
        CHECK(worst <= 12);
    }
}

TEST(an_actor_drawn_into_the_rebuilt_background_is_not_shown_twice_when_it_takes_its_first_step) {
    // after a rebuilt screen (a new life, READY, a level start) the game's background still holds the images of the actors (they are only erased with their first step); the window shows an
    // older background for a moment while the actor's sprite is already on its way: the actor must not be seen in two places
    for (const ColourMode mode : {ColourMode::Original, ColourMode::NativeMono}) {
        GameWindow w(GameWindowOptions{4, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        setClient(w.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w.setColourMode(mode);
        constexpr std::int64_t ms = 1'000'000;
        const std::int64_t t0 = 9'000'000'000LL;
        hires::Page first;
        blob(first, 100, 80);
        w.setFrame(first, first, std::span<const app::GameWindow::FrameMove>(), false, t0);   // the rebuilt picture: the actor is part of the background
        for (int k = 1; k <= 6; ++k) {
            hires::Page bg, page, image;
            blob(page, 100 + 2 * k, 80);
            blob(image, 100 + 2 * k, 80);
            const app::GameWindow::FrameMove mv{1, 100 + 2 * k, 80, image};
            w.setFrame(page, bg, std::span<const app::GameWindow::FrameMove>(&mv, 1), true, t0 + k * 60 * ms);
        }
        w.setFps(app::FpsMode::Fps144);
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        const app::Viewport vp = w.renderInfo().viewport;
        int doubled = 0, shown = 0;
        for (int t = 61; t <= 300; t += 4) {   // from just after the first step was published
            w.setInterpolationClockForTests(t0 + t * ms);
            CHECK(w.captureFrame(got, cw, ch));
            // the leftmost lit pixel in the row: the old place of the actor is x 100 .. 104; its sprite never goes left of 102 on its way
            const int left = leftmostLit(got, cw, vp, 82);
            ++shown;
            if (left >= 0 && left < 102 * vp.scale - vp.scale / 2 && left / vp.scale < 102) ++doubled;
        }
        std::printf("    %s: in %d pictures after the first step, the old image (baked into the background) was seen next to the sprite in %d\n", mode == ColourMode::NativeMono ? "monochrome" : "colour", shown, doubled);
        CHECK(doubled == 0);
    }
}

TEST(the_colour_fringe_a_sprite_casts_on_a_wall_is_shown_at_the_step_and_follows_only_where_the_wall_is) {
    // a ghost's image changes the palette of its bytes, so the wall pixels beside it change colour (the purple shadow on the walls): at the time of a step the smooth picture has them exactly as the
    // original's page, and while it glides they appear only on wall pixels (never on the empty maze)
    for (const ColourMode mode : {ColourMode::Original, ColourMode::NativeMono}) {
        GameWindow w(GameWindowOptions{4, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        setClient(w.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w.setColourMode(mode);
        constexpr std::int64_t ms = 1'000'000;
        const std::int64_t t0 = 7'000'000'000LL;
        hires::Page bg;
        for (int y = 70; y < 92; ++y) hires::plotPixel(bg, 62, y);   // a wall
        const auto pageAt = [&](int k) {
            hires::Page comp = bg;
            blob(comp, 40 + 2 * k, 80);
            const std::size_t at = hires::rowOffset(82) + static_cast<std::size_t>(hires::pixelCell(62).column);
            comp.set(at, static_cast<std::uint8_t>(comp.byte(at) & 0x7F));   // the wall's byte beside the sprite changes its palette
            return comp;
        };
        for (int k = 0; k < 14; ++k) {
            hires::Page image;
            blob(image, 40 + 2 * k, 80);
            const app::GameWindow::FrameMove mv{0, 40 + 2 * k, 80, image};
            w.setFrame(pageAt(k), bg, std::span<const app::GameWindow::FrameMove>(&mv, 1), true, t0 + k * 60 * ms);
        }
        w.setFps(app::FpsMode::Fps144);
        w.setInterpolationClockForTests(t0 + 6 * 60 * ms + 72 * ms);
        std::vector<std::uint32_t> got, plain;
        int cw = 0, ch = 0, cw2 = 0, ch2 = 0;
        CHECK(w.captureFrame(got, cw, ch));
        GameWindow w2(GameWindowOptions{4, true});
        CHECK(w2.ok());
        if (!w2.ok()) return;
        setClient(w2.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w2.setColourMode(mode);
        w2.setPage(pageAt(6));
        CHECK(w2.captureFrame(plain, cw2, ch2));
        int differs = 0;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) differs += (got[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(x)] & 0xFFFFFF) != (plain[static_cast<std::size_t>(y) * static_cast<std::size_t>(cw2) + static_cast<std::size_t>(x)] & 0xFFFFFF);
        std::printf("    %s: at the step the smooth picture differs from the original's page in %d pixels\n", mode == ColourMode::NativeMono ? "monochrome" : "colour", differs);
        CHECK(differs == 0);
    }
}

TEST(a_gliding_sprite_carries_only_its_own_pixels_not_the_background_dots_its_byte_recolours) {
    struct Variant { ColourMode mode; bool withImage; };
    // (the last one: without the actor's image the window falls back to every pixel that differs from the background, the way that smeared: the test must see the smear there)
    for (const Variant v : {Variant{ColourMode::Original, true}, Variant{ColourMode::NativeMono, true}, Variant{ColourMode::Original, false}}) {
        const ColourMode mode = v.mode;
        GameWindow w(GameWindowOptions{4, true});
        CHECK(w.ok());
        if (!w.ok() || !w.usesDirect3d()) return;
        setClient(w.hwnd(), 280 * 4, 192 * 4);
        pump(30);
        w.setColourMode(mode);
        constexpr std::int64_t ms = 1'000'000;
        const std::int64_t t0 = 7'000'000'000LL;
        hires::Page bg;
        hires::plotPixel(bg, 60, 82);   // a lone dot (violet): the background
        for (int k = 0; k < 14; ++k) {
            hires::Page comp = bg, image;
            blob(comp, 40 + 2 * k, 80);
            blob(image, 40 + 2 * k, 80);
            // the sprite's byte also has its palette bit changed where the dot is: the dot is drawn violet in the page, blue in the background (what a ghost's image does to the dots in its bytes)
            const std::size_t at = hires::rowOffset(82) + static_cast<std::size_t>(hires::pixelCell(60).column);
            comp.set(at, static_cast<std::uint8_t>(comp.byte(at) & 0x7F));
            const app::GameWindow::FrameMove mv{0, 40 + 2 * k, 80, v.withImage ? image : hires::Page()};
            w.setFrame(comp, bg, std::span<const app::GameWindow::FrameMove>(&mv, 1), true, t0 + k * 60 * ms);
        }
        w.setFps(app::FpsMode::Fps144);
        std::vector<std::uint32_t> got;
        int cw = 0, ch = 0;
        const app::Viewport vp = w.renderInfo().viewport;
        long recoloured = 0, sprites = 0;
        for (int i = 0; i <= 40; ++i) {
            w.setInterpolationClockForTests(t0 + 300 * ms + 72 * ms + i * 60 * ms / 5);
            CHECK(w.captureFrame(got, cw, ch));
            for (int y = 0; y < vp.h; ++y)
                for (int x = 0; x < vp.w; ++x) {
                    const std::uint32_t p = got[static_cast<std::size_t>(vp.y + y) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(vp.x + x)];
                    // (the dot's own place: the colour fringe of the sprite may recolour the dot itself while the sprite is on it; anywhere else the colour would be a smear)
                    const bool onTheDot = x / 4 >= 59 && x / 4 <= 61 && y / 4 >= 81 && y / 4 <= 83;
                    if (mode == ColourMode::Original && !(v.withImage && onTheDot) && (p & 0xFFFFFF) == (video::kColour[1] & 0xFFFFFF)) {   // the recoloured dot's colour (violet) anywhere in the picture
                        if (recoloured == 0) std::printf("      first violet pixel: picture %d at (%d, %d) game (%d, %d), smooth %d, sprites %zu\n", i, x, y, x / 4, y / 4, w.smoothMotion() ? 1 : 0, w.smoothSpriteCount());
                        ++recoloured;
                    }
                    sprites += ((p >> 8) & 0xFF) > 0x80 && x < 62 * 4;   // (lit: white, or the phosphor's green)
                }
        }
        std::printf("    %s: in 41 pictures of the glide, pixels of the recoloured dot's colour: %ld (they would be dragged along with the sprite if it took the background's pixels); sprite pixels seen: %ld\n", mode == ColourMode::NativeMono ? "monochrome" : "colour", recoloured, sprites);
        if (v.withImage) CHECK(recoloured == 0 && sprites > 1000);
        else CHECK(recoloured > 0);   // (the old way: the dot's recoloured copy travels with the sprite)
    }
}

// ---------------------------------------------------------------- Controllers in the window (gamepad.h)

TEST(a_controller_opens_and_drives_the_pause_menu_and_before_a_game_its_presses_wait_for_the_program) {
    GameWindow w(GameWindowOptions{3, true});
    CHECK(w.ok());
    if (!w.ok()) return;
    app::GamepadHub hub;
    w.setGamepad(&hub);
    const auto pad = [&](std::uint16_t buttons, bool present = true) {
        app::PadState s;
        app::parseXInput(buttons, 0, 0, s);
        hub.injectForTests(s, present);
        w.padTickForTests();
    };
    pad(0);   // an idle controller
    CHECK(!w.menuOpen() && w.inputDevice() == 0);
    // Start opens the menu; the device in use is now the Xbox controller; Start again closes it
    pad(0x0010);
    CHECK(w.menuOpen() && w.inputDevice() == 1);
    pad(0);
    pad(0x0010);
    CHECK(!w.menuOpen());
    pad(0);
    // Start, D-pad down, A on Graphics Settings, B (back) to the main page, A on Resume
    pad(0x0010);
    pad(0);
    pad(0x0002);   // down: Graphics Settings
    pad(0);
    pad(0x1000);   // A: opens that page
    pad(0);
    pad(0x2000);   // B: back to the main page
    pad(0);
    CHECK(w.menuOpen());
    pad(0x0001);   // up: Resume
    pad(0);
    pad(0x1000);   // A: Resume
    pad(0);
    CHECK(!w.menuOpen());
    // the keyboard is the device in use again after a key
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_SPACE, 1);
    CHECK(w.inputDevice() == 0);
    // a PlayStation pad is device 2
    {
        app::PadState s;
        const std::uint8_t r[64] = {0x01, 128, 128, 128, 128, 0x28, 0, 0};   // cross held (0x20) with no direction (hat 8)
        app::parseDualShock4(r, sizeof(r), s);
        hub.injectForTests(s, true);
        w.padTickForTests();
        CHECK(w.inputDevice() == 2);
    }
    // no game running (the boot menus, the attract loop, the prompts): no menu, the presses are for the program
    w.setMenuAllowed(false);
    pad(0);
    pad(0x0010);
    CHECK(!w.menuOpen());
    pad(0);
    CHECK(!w.popPadPress());
    pad(0x1000);
    pad(0);
    pad(0x2000);
    pad(0);
    pad(0x0004);   // left
    CHECK(w.popPadPress() == GameWindow::PadPress::Confirm);
    CHECK(w.popPadPress() == GameWindow::PadPress::Back);
    CHECK(w.popPadPress() == GameWindow::PadPress::Left);
    CHECK(!w.popPadPress());
    // a controller that is held while it appears does not press anything; none at all: nothing happens
    pad(0, false);
    pad(0x1000);
    CHECK(!w.popPadPress());
}

// ---------------------------------------------------------------- Achievements in the window

#include "../src/app/achievementbook.h"
#include "../src/core/achievements.h"

TEST(an_unlocked_achievement_shows_a_pop_up_over_the_picture_and_the_page_shows_the_progress) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "pacman_ach_window_test";
    std::filesystem::remove_all(dir);
    app::AchievementBook book((dir / "achievements.ini").wstring());
    book.load();
    GameWindow w(GameWindowOptions{4, true});
    CHECK(w.ok());
    if (!w.ok() || !w.usesDirect3d()) return;
    core::CharacterRom rom;
    if (!loadFont(rom)) return;
    w.setMenuFont(rom);
    w.setAchievements(&book);
    setClient(w.hwnd(), 280 * 4, 192 * 4);
    pump(30);
    hires::Page page;
    w.setPage(page);   // an empty (black) picture
    std::vector<std::uint32_t> got;
    int cw = 0, ch = 0;
    const auto litIn = [&](int x0, int y0, int x1, int y1) {
        CHECK(w.captureFrame(got, cw, ch));
        const app::Viewport vp = w.renderInfo().viewport;
        long lit = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) lit += (got[static_cast<std::size_t>(vp.y + y * vp.scale + vp.scale / 2) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(vp.x + x * vp.scale + vp.scale / 2)] & 0xFFFFFF) != 0;
        return lit;
    };
    const int x0 = PauseMenu::kToastX, y0 = PauseMenu::kToastY, x1 = x0 + PauseMenu::kToastW, y1 = y0 + PauseMenu::kToastH;
    CHECK(litIn(x0, y0, x1, y1) == 0);                         // nothing before an achievement
    CHECK(book.unlock(core::kCherry));
    const long shown = litIn(x0, y0, x1, y1);
    std::printf("    the pop-up lights %ld dots of its box\n", shown);
    CHECK(shown > 300);                                        // the frame, the trophies, two lines of text
    CHECK(litIn(0, 40, 280, 192) == 0);                        // and nothing outside the box
    // the menu's page counts what is unlocked
    PauseMenu m;
    m.show();
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Select);
    PauseMenu::View v;
    std::vector<std::uint8_t> a, b;
    v.achievements = 0;
    m.render(rom, v, a);
    v.achievements = book.mask();
    m.render(rom, v, b);
    CHECK(a != b);   // a check mark instead of a lock, and the totals in the title
    std::filesystem::remove_all(dir);
}


// ---- TASK-034-VIBRATION: the setting, its patterns, the settings file and the menu entry ----
TEST(vibration_setting_names_cycle_patterns_scale_and_the_settings_file_keeps_the_choice) {
    using app::RumbleEvent;
    using app::VibrationLevel;
    CHECK(app::kVibrationLevelCount == 3);   // Off / Light / Heavy, as in every port
    CHECK(std::string(app::vibrationKey(VibrationLevel::Off)) == "off" && std::string(app::vibrationKey(VibrationLevel::Heavy)) == "heavy");
    CHECK(std::string(app::vibrationLabel(VibrationLevel::Light)) == "LIGHT" && std::string(app::vibrationLabel(VibrationLevel::Heavy)) == "HEAVY" && std::string(app::vibrationLabel(VibrationLevel::Off)) == "OFF");
    CHECK(app::nextVibration(VibrationLevel::Off, 1) == VibrationLevel::Light && app::nextVibration(VibrationLevel::Heavy, 1) == VibrationLevel::Off && app::nextVibration(VibrationLevel::Off, -1) == VibrationLevel::Heavy);
    VibrationLevel l = VibrationLevel::Off;
    CHECK(app::parseVibration("light", l) && l == VibrationLevel::Light && !app::parseVibration("max", l) && l == VibrationLevel::Light);
    CHECK(app::parseVibration("low", l) && l == VibrationLevel::Light && app::parseVibration("high", l) && l == VibrationLevel::Heavy);   // an older settings file
    l = VibrationLevel::Off;
    CHECK(app::parseVibration("medium", l) && l == VibrationLevel::Heavy);   // the old default, now gone, becomes the new one
    // Off plays nothing; every event has a pattern at the other levels, and Heavy never runs a motor less hard than Light
    for (const RumbleEvent e : {RumbleEvent::PowerPill, RumbleEvent::GhostEaten, RumbleEvent::Caught, RumbleEvent::LevelComplete, RumbleEvent::GameOver, RumbleEvent::Test}) {
        CHECK(app::rumbleFor(e, VibrationLevel::Off).empty());
        const auto lo = app::rumbleFor(e, VibrationLevel::Light), hi = app::rumbleFor(e, VibrationLevel::Heavy);
        CHECK(!lo.empty() && lo.size() == hi.size());
        for (std::size_t i = 0; i < hi.size(); ++i) {
            CHECK(lo[i].ms == hi[i].ms);   // the timing is the same, only the strength changes
            CHECK(lo[i].strong <= hi[i].strong && lo[i].weak <= hi[i].weak);
        }
    }
    // Heavy is the full pattern; a tap is short
    const auto caught = app::rumbleFor(RumbleEvent::Caught, VibrationLevel::Heavy);
    CHECK(caught.size() == 3 && caught[0].strong == 255);
    int total = 0;
    for (const auto& st : app::rumbleFor(RumbleEvent::PowerPill, VibrationLevel::Heavy)) total += st.ms;
    CHECK(total <= 150);
    // the settings file: the default is Heavy, the choice round-trips, a bad word is ignored
    Settings d;
    CHECK(d.vibration == VibrationLevel::Heavy);
    Settings s;
    s.vibration = VibrationLevel::Off;
    CHECK(SettingsStore::parse(SettingsStore::format(s)).vibration == VibrationLevel::Off);
    s.vibration = VibrationLevel::Light;
    CHECK(SettingsStore::parse(SettingsStore::format(s)).vibration == VibrationLevel::Light);
    CHECK(SettingsStore::parse("vibration=HIGH\n").vibration == VibrationLevel::Heavy && SettingsStore::parse("vibration=loud\n").vibration == VibrationLevel::Heavy);
}

TEST(vibration_window_plays_the_events_on_the_controller_in_use_and_the_menu_changes_the_level) {
    using app::RumbleEvent;
    using app::VibrationLevel;
    GameWindow w(GameWindowOptions{3, false});
    app::GamepadHub hub;
    app::PadState ps;
    ps.kind = app::PadKind::XInput;
    hub.injectForTests(ps, true);
    w.setGamepad(&hub);
    w.vibrate(RumbleEvent::GhostEaten);   // Heavy by default
    CHECK(hub.rumbleLogForTests().size() == 1 && hub.rumbleLogForTests()[0] == app::rumbleFor(RumbleEvent::GhostEaten, VibrationLevel::Heavy));
    w.setVibration(VibrationLevel::Off);
    w.vibrate(RumbleEvent::Caught);
    CHECK(hub.rumbleLogForTests().size() >= 2 && hub.rumbleLogForTests().back().empty());   // Off: the motors are stopped, nothing plays
    CHECK(w.vibration() == VibrationLevel::Off);
    const std::size_t before = hub.rumbleLogForTests().size();
    w.setVibration(VibrationLevel::Heavy);   // the change is felt at once
    CHECK(hub.rumbleLogForTests().size() == before + 1 && hub.rumbleLogForTests().back() == app::rumbleFor(RumbleEvent::Test, VibrationLevel::Heavy));
    w.cycleVibration(1);
    CHECK(w.vibration() == VibrationLevel::Off);
}

// ---------------------------------------------------------------- The light bar (lightbar.h, TASK-034-LIGHTBAR)

TEST(lightbar_setting_names_cycle_and_the_settings_file_keeps_the_choice) {
    using app::LightbarLevel;
    CHECK(app::kLightbarLevelCount == 2);   // Off / On, as in every port
    CHECK(std::string(app::lightbarKey(LightbarLevel::Off)) == "off" && std::string(app::lightbarKey(LightbarLevel::On)) == "on");
    CHECK(std::string(app::lightbarLabel(LightbarLevel::On)) == "ON" && std::string(app::lightbarLabel(LightbarLevel::Off)) == "OFF");
    CHECK(app::nextLightbar(LightbarLevel::Off, 1) == LightbarLevel::On && app::nextLightbar(LightbarLevel::On, 1) == LightbarLevel::Off && app::nextLightbar(LightbarLevel::Off, -1) == LightbarLevel::On && app::nextLightbar(LightbarLevel::On, -1) == LightbarLevel::Off);
    LightbarLevel l = LightbarLevel::Off;
    CHECK(app::parseLightbar("on", l) && l == LightbarLevel::On && !app::parseLightbar("max", l) && l == LightbarLevel::On);
    for (const char* old : {"light", "medium", "heavy", "low", "high"}) {   // an older settings file: the light is on
        l = LightbarLevel::Off;
        CHECK(app::parseLightbar(old, l) && l == LightbarLevel::On);
    }
    CHECK(app::parseLightbar("off", l) && l == LightbarLevel::Off);
    CHECK(app::lightbarPercent(LightbarLevel::Off) == 0 && app::lightbarPercent(LightbarLevel::On) == 100);
    Settings d;
    CHECK(d.lightbar == LightbarLevel::On);
    Settings s;
    s.lightbar = LightbarLevel::Off;
    CHECK(SettingsStore::parse(SettingsStore::format(s)).lightbar == LightbarLevel::Off);
    CHECK(SettingsStore::parse("lightbar=HIGH\n").lightbar == LightbarLevel::On && SettingsStore::parse("lightbar=bright\n").lightbar == LightbarLevel::On);
    CHECK(SettingsStore::parse("vibration=off\n").lightbar == LightbarLevel::On);   // (an older settings file has no such key)
}

TEST(lightbar_shows_only_colours_the_apple_ii_screen_shows_and_follows_the_moment) {
    using namespace app;
    using video::PixelClass;
    const Rgb white = paletteRgb(PixelClass::White), blue = paletteRgb(PixelClass::Blue);
    const Rgb fullWhite{255, 255, 255}, paletteBlue{0x14, 0xCF, 0xFD}, black{0, 0, 0}, phosphor{51, 255, 97};
    // the ghosts' colours as read from the oracle's pages: ghost 1 orange, 2 violet, 3 white, 4 green
    CHECK(ghostColour(0) == paletteRgb(PixelClass::Orange) && ghostColour(1) == paletteRgb(PixelClass::Violet) && ghostColour(2) == white && ghostColour(3) == paletteRgb(PixelClass::Green));
    CHECK(white == fullWhite && blue == paletteBlue);   // the numbers of the picture (video/colour.h)
    LightScene s;
    s.level = LightbarLevel::On;
    s.playing = true;
    s.lives = 3;
    // Off leaves the pad alone
    LightScene off = s;
    off.level = LightbarLevel::Off;
    CHECK(!lightFor(off, 0).control);
    // playing: white
    CHECK(lightFor(s, 0).control && lightFor(s, 0).rgb == white);
    // the ghosts are blue: blue above $7F, then blue and white by bit 4 of the low byte (the ghosts' own flashing)
    s.frightened = true;
    s.timer = 0x0140;
    CHECK(lightFor(s, 0).rgb == blue);
    s.timer = 0x0080;
    CHECK(lightFor(s, 0).rgb == blue);
    s.timer = 0x0070;
    CHECK(lightFor(s, 0).rgb == blue);
    s.timer = 0x0060;
    CHECK(lightFor(s, 0).rgb == white);
    s.timer = 0x0000;
    CHECK(lightFor(s, 0).rgb == white);
    s.frightened = false;
    // the menus, the attract game and the pause menu: dim white
    LightScene idle = s;
    idle.playing = false;
    CHECK(lightFor(idle, 0).rgb == scaleRgb(white, kDimPercent) && lightFor(idle, 0).leds == 0x04);
    LightScene paused = s;
    paused.paused = true;
    CHECK(lightFor(paused, 0).rgb == scaleRgb(white, kDimPercent) && lightFor(paused, 0).leds == playerLedsFor(3));   // (the lives stay on the LEDs)
    // the player LEDs: Sony's patterns for 1 to 5 lives
    CHECK(playerLedsFor(0) == 0x00 && playerLedsFor(1) == 0x04 && playerLedsFor(2) == 0x0A && playerLedsFor(3) == 0x15 && playerLedsFor(4) == 0x1B && playerLedsFor(5) == 0x1F && playerLedsFor(9) == 0x1F);
    CHECK(lightFor(s, 0).leds == 0x15);
    // a ghost eaten: a flash in that ghost's colour that settles back into the colour of the moment
    s.cue = LightCue::GhostEaten;
    s.cueGhost = 1;
    s.cueStartMs = 1000;
    CHECK(lightFor(s, 1000).rgb == ghostColour(1) && lightFor(s, 1000 + kCueEatenMs).rgb == white);
    CHECK(lightFor(s, 1000 + kCueEatenMs / 2).rgb != ghostColour(1) && lightFor(s, 1000 + kCueEatenMs / 2).rgb != white);
    CHECK(lightFor(s, 500).rgb == white);   // (an event in the future is not shown)
    // Pac-Man caught: the catcher's colour, then fading to dark, then the light comes back
    s.cue = LightCue::Caught;
    s.cueGhost = 0;
    CHECK(lightFor(s, 1000).rgb == ghostColour(0) && lightFor(s, 1000 + kCueCaughtFlashMs).rgb == ghostColour(0));
    CHECK(lightFor(s, 1000 + kCueCaughtFlashMs + kCueCaughtFadeMs / 2).rgb == scaleRgb(ghostColour(0), 50));
    CHECK(lightFor(s, 1000 + kCueCaughtFlashMs + kCueCaughtFadeMs).rgb == black);
    CHECK(lightFor(s, 1000 + kCueCaughtFlashMs + kCueCaughtFadeMs + kCueFadeInMs / 2).rgb == scaleRgb(white, 50));
    CHECK(lightFor(s, 1000 + kCueCaughtFlashMs + kCueCaughtFadeMs + kCueFadeInMs).rgb == white);
    // a level completed: blue and white by turns, then the colour of the moment
    s.cue = LightCue::LevelComplete;
    for (int i = 0; i < kCueLevelSteps; ++i) CHECK(lightFor(s, 1000 + static_cast<std::uint64_t>(i) * kCueLevelStepMs + 5).rgb == (i % 2 == 0 ? blue : white));
    s.frightened = true;
    s.timer = 0x0140;
    CHECK(lightFor(s, 1000 + static_cast<std::uint64_t>(kCueLevelSteps) * kCueLevelStepMs).rgb == blue);   // (after the steps: the colour of the moment)
    s.frightened = false;
    // the game over: fades out
    s.cue = LightCue::GameOver;
    s.cueGhost = 3;   // (the last catch is by a ghost too: its colour flashes first)
    CHECK(lightFor(s, 1000).rgb == ghostColour(3) && lightFor(s, 1000 + kCueCaughtFlashMs).rgb == ghostColour(3));
    CHECK(lightFor(s, 1000 + kCueCaughtFlashMs + kCueGameOverMs / 2).rgb == scaleRgb(ghostColour(3), 50) && lightFor(s, 1000 + kCueCaughtFlashMs + kCueGameOverMs).rgb == black);
    CHECK(lightFor(s, 1000 + kCueCaughtFlashMs + kCueGameOverMs + kCueFadeInMs).rgb == white);
    // without an event the steady colours are exactly the palette's: white or blue, whatever the timer
    s.cue = LightCue::None;
    for (const bool frightened : {false, true}) {
        s.frightened = frightened;
        for (const int t : {0x0000, 0x0010, 0x0070, 0x0140}) {
            s.timer = static_cast<std::uint16_t>(t);
            const Rgb got = lightFor(s, 0).rgb;
            CHECK(got == white || got == blue);
        }
    }
    // Native Black & White: the phosphor's colour at the brightness of the colour it replaces (white = the phosphor's peak)
    LightScene mono;
    mono.level = LightbarLevel::On;
    mono.playing = true;
    mono.mono = true;
    CHECK(lightFor(mono, 0).rgb == phosphor);
    mono.frightened = true;
    mono.timer = 0x0140;
    const Rgb monoBlue = lightFor(mono, 0).rgb;   // blue is darker than white in the phosphor: the same hue, less light
    CHECK(monoBlue.g < 255 && monoBlue.g > 100 && monoBlue.r < 51 && monoBlue.b < 97);
}

TEST(lightbar_window_feeds_the_pad_and_the_level_the_menu_and_the_colour_mode_change_it) {
    using namespace app;
    using video::PixelClass;
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    GamepadHub hub;
    const Rgb phosphor{51, 255, 97};

    PadState ps;
    ps.kind = PadKind::DualSense;
    hub.injectForTests(ps, true);
    w.setGamepad(&hub);
    const Rgb white = paletteRgb(PixelClass::White);
    w.lightGame(true, false, 0, 3);   // a game, On by default
    CHECK(!hub.lightLogForTests().empty() && hub.lightLogForTests().back().control && hub.lightLogForTests().back().rgb == white && hub.lightLogForTests().back().leds == playerLedsFor(3));
    w.setLightbar(LightbarLevel::Off);   // Off: the pad's own light is left alone
    CHECK(w.lightbar() == LightbarLevel::Off && !hub.lightLogForTests().back().control);
    w.setLightbar(LightbarLevel::On);
    CHECK(hub.lightLogForTests().back().control && hub.lightLogForTests().back().rgb == white);
    w.cycleLightbar(1);   // On -> Off
    CHECK(w.lightbar() == LightbarLevel::Off && !hub.lightLogForTests().back().control);
    w.setLightbar(LightbarLevel::On);
    // Native Black & White: the light follows the picture's mode
    w.setColourMode(ColourMode::NativeMono);
    CHECK(hub.lightLogForTests().back().rgb == phosphor);
    w.setColourMode(ColourMode::Original);
    CHECK(hub.lightLogForTests().back().rgb == white);
    // an event
    w.lightCue(LightCue::GhostEaten, 3);
    CHECK(hub.lightLogForTests().back().rgb == ghostColour(3));
    w.lightCue(LightCue::None, 0);
    // the power pill: blue
    w.lightGame(true, true, 0x0200, 3);
    CHECK(hub.lightLogForTests().back().rgb == paletteRgb(PixelClass::Blue));
    // the pause menu: Esc opens it and the light goes dim; Esc closes it again
    w.lightGame(true, false, 0, 3);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(w.menuOpen() && hub.lightLogForTests().back().rgb == scaleRgb(white, kDimPercent));
    SendMessageW(w.hwnd(), WM_KEYUP, VK_ESCAPE, 1);
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen() && hub.lightLogForTests().back().rgb == white);
    // not in a game (the menus, the attract game): dim, with the first player's LED
    w.lightGame(false, false, 0, 0);
    CHECK(hub.lightLogForTests().back().rgb == scaleRgb(white, kDimPercent) && hub.lightLogForTests().back().leds == 0x04);
}

TEST(the_game_pauses_by_itself_when_the_window_is_left_or_the_controller_is_pulled_out) {
    GameWindow w(GameWindowOptions{3, false});
    CHECK(w.ok());
    if (!w.ok()) return;
    SendMessageW(w.hwnd(), WM_ACTIVATEAPP, TRUE, 0);
    CHECK(!w.menuOpen());   // coming to the front does nothing
    SendMessageW(w.hwnd(), WM_ACTIVATEAPP, FALSE, 0);
    CHECK(w.menuOpen());
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    CHECK(!w.menuOpen());
    app::GamepadHub hub;
    w.setGamepad(&hub);
    app::PadState s;
    app::parseXInput(0, 0, 0, s);
    hub.injectForTests(s, true);
    w.padTickForTests();
    CHECK(!w.menuOpen());
    hub.injectForTests(s, false);   // pulled out
    w.padTickForTests();
    CHECK(w.menuOpen());
    SendMessageW(w.hwnd(), WM_KEYDOWN, VK_ESCAPE, 1);
    w.padTickForTests();            // still out: it does not pause again
    CHECK(!w.menuOpen());
    w.setMenuAllowed(false);        // no game running: nothing to pause
    SendMessageW(w.hwnd(), WM_ACTIVATEAPP, FALSE, 0);
    CHECK(!w.menuOpen());
}


TEST(change_keys_page_binds_two_keys_for_each_direction) {
    using pacman::app::KeyBindings;
    using pacman::app::PauseMenu;
    PauseMenu m;
    m.show();
    m.key(PauseMenu::Key::Down); m.key(PauseMenu::Key::Down); m.key(PauseMenu::Key::Down); m.key(PauseMenu::Key::Down);   // Controls
    m.key(PauseMenu::Key::Select);
    while (m.controlsDevice() != 0) m.key(PauseMenu::Key::Right);   // the keyboard
    m.key(PauseMenu::Key::Down);
    m.key(PauseMenu::Key::Select);   // Change Bindings
    CHECK(m.page() == PauseMenu::Page::Keys && !m.capturing() && m.keySlot() == 0);
    m.key(PauseMenu::Key::Right);
    CHECK(m.keySlot() == 1);
    CHECK(m.key(PauseMenu::Key::Select) == PauseMenu::Action::None && m.capturing());
    CHECK(m.capture(0x1B) == PauseMenu::Action::None && !m.capturing());   // Esc cancels
    m.key(PauseMenu::Key::Select);
    CHECK(m.capture(0x20) == PauseMenu::Action::None && m.capturing() && !m.note().empty());   // Space keeps its job: refused, still waiting
    CHECK(m.capture('I') == PauseMenu::Action::BindKey && !m.capturing() && m.keyDirection() == 0 && m.keySlot() == 1 && m.capturedKey() == 'I');
    m.key(PauseMenu::Key::Select);
    CHECK(m.capture(0x2E) == PauseMenu::Action::BindKey && m.capturedKey() == 0);   // Delete empties the place
    m.key(PauseMenu::Key::Select);
    m.key(PauseMenu::Key::Up);   // a pad's menu key while waiting cancels
    CHECK(!m.capturing());
    for (int i = 0; i < 4; ++i) m.key(PauseMenu::Key::Down);
    CHECK(m.selected() == 4 && m.key(PauseMenu::Key::Select) == PauseMenu::Action::ResetKeys);
    // the table itself
    KeyBindings k;
    CHECK(pacman::app::directionOf(k, 0x26) == 0 && pacman::app::directionOf(k, 0x28) == 1 && pacman::app::directionOf(k, 0x25) == 2 && pacman::app::directionOf(k, 0x27) == 3 && pacman::app::directionOf(k, 'A') == -1);
    CHECK(pacman::app::bindKey(k, 0, 1, 'W') && k.vk[0][1] == 'W');
    CHECK(pacman::app::bindKey(k, 1, 0, 'W') && k.vk[1][0] == 'W' && k.vk[0][1] == 0x28);   // changes places
    const KeyBindings before = k;
    CHECK(!pacman::app::bindKey(k, 0, 0, 0x1B) && !pacman::app::bindKey(k, 0, 0, 0x31) && !pacman::app::bindKey(k, 0, 0, 0x71) && k == before);
    CHECK(pacman::app::keystrokeOf(0) == 0xC1 && pacman::app::keystrokeOf(1) == 0xDA && pacman::app::keystrokeOf(2) == 0x88 && pacman::app::keystrokeOf(3) == 0x95);
    for (unsigned vk = 1; vk < 256; ++vk) CHECK(pacman::app::keyFromName(pacman::app::keyName(vk)) == vk);
    // the controls page's movement row
    CHECK(PauseMenu::controlRows(0, KeyBindings{})[0].second.find("A Z") != std::string::npos && PauseMenu::controlRows(0, k)[0].second == "SEE CHANGE KEYS");
}
