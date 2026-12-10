#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "gamewindow.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <cstring>

#include <windowsx.h>

#include "../video/colour.h"
#include "precisesleep.h"

namespace pacman::app {
namespace {

constexpr int kW = 280;
constexpr int kH = 192;
constexpr UINT_PTR kRefreshTimer = 1, kPadTimer = 2;
constexpr const wchar_t* kClass = L"PacmanApplePortGameWindow";
constexpr std::size_t kMaxQueuedKeys = 64;
constexpr int kMinClientW = kW / 2, kMinClientH = kH / 2;   // smallest picture area: half size

}  // namespace

GameWindow::GameWindow(const GameWindowOptions& options) {
    // True pixels on every monitor (no Windows bitmap scaling, which would blur the picture and misplace a full-screen window on a monitor with another scale setting)
    {
        using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        const auto setContext = reinterpret_cast<SetContext>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")));
        if (!(setContext && setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))) SetProcessDPIAware();
    }
    scale_ = std::clamp(options.scale, 1, 8);
    muted_ = options.muted;
    menuAllowed_ = options.menuAllowed;
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = &GameWindow::proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    page_.clear(0);  // black until the emulation thread sets a page
    RECT r{0, 0, kW * scale_, kH * scale_};
    const DWORD style = WS_OVERLAPPEDWINDOW;   // resizable, with maximize
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, GetDpiForSystem());
    hwnd_ = CreateWindowW(kClass, L"Pac-Man (Apple II port)", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                          inst, this);
    if (!hwnd_) return;
    HDC dc = GetDC(hwnd_);
    const int hz = GetDeviceCaps(dc, VREFRESH);
    ReleaseDC(hwnd_, dc);
    refreshHz_ = hz >= 24 && hz <= 500 ? static_cast<unsigned>(hz) : 60u;
    // WM_TIMER is coarse (about 15.6 ms); good enough for the first version, a better refresh source can replace it later
    SetTimer(hwnd_, kRefreshTimer, std::max(1u, 1000u / refreshHz_), nullptr);
    SetTimer(hwnd_, kPadTimer, 8, nullptr);   // the controller: edges and the menu's repeats (coarse, like the refresh timer: a menu does not need more)
    char* gdiOnly = nullptr;
    _dupenv_s(&gdiOnly, nullptr, "PACMAN_GDI");
    const bool useGdi = gdiOnly != nullptr && gdiOnly[0] != 0 && gdiOnly[0] != '0';   // PACMAN_GDI=1 forces the GDI fallback
    free(gdiOnly);
    if (!useGdi) {   // Direct3D 11 draws the picture; GDI stays as the fallback
        auto renderer = std::make_unique<D3dRenderer>();
        if (renderer->init(hwnd_)) d3d_ = std::move(renderer);
    }
    if (options.visible) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }
}

GameWindow::~GameWindow() {
    if (hwnd_) DestroyWindow(hwnd_);
}

namespace {
std::int64_t nowNsQpc();
}

void GameWindow::setPage(const hires::Page& page) {
    auto snap = std::make_shared<Snap>();   // (a picture that is not taken apart: the smooth motion shows it as it is)
    snap->tNs = nowNsQpc();
    snap->page = page;
    snap->bg = page;
    std::lock_guard<std::mutex> lock(mutex_);
    snap->seq = nextSeq_++;
    shared_.push_back(std::move(snap));
    while (shared_.size() > 160) shared_.pop_front();
    page_ = page;
    useImage_ = false;
    monoDotsValid_ = false;
    ++pageVersion_;
}

void GameWindow::setFrame(const hires::Page& page, const hires::Page& background, std::span<const FrameMove> moves, bool interpolatable, std::int64_t tNs) {
    auto snap = std::make_shared<Snap>();
    snap->tNs = tNs;
    snap->page = page;
    snap->bg = background;
    snap->moves.assign(moves.begin(), moves.end());
    snap->interp = interpolatable;
    std::lock_guard<std::mutex> lock(mutex_);
    snap->seq = nextSeq_++;
    page_ = page;
    useImage_ = false;
    monoDotsValid_ = false;
    ++pageVersion_;
    shared_.push_back(std::move(snap));
    while (shared_.size() > 160) shared_.pop_front();
}

void GameWindow::setImage(std::span<const std::uint32_t> argb) {
    if (argb.size() < static_cast<std::size_t>(kW) * kH) return;
    std::lock_guard<std::mutex> lock(mutex_);
    image_.assign(argb.begin(), argb.begin() + static_cast<std::ptrdiff_t>(kW) * kH);
    useImage_ = true;
    monoDotsValid_ = false;
    ++pageVersion_;
}

void GameWindow::setImage(std::span<const std::uint32_t> argb, std::span<const std::uint8_t> dots) {
    if (argb.size() < static_cast<std::size_t>(kW) * kH || dots.size() < static_cast<std::size_t>(video::kDotsW) * video::kDotsH) return;
    std::lock_guard<std::mutex> lock(mutex_);
    image_.assign(argb.begin(), argb.begin() + static_cast<std::ptrdiff_t>(kW) * kH);
    monoDots_.assign(dots.begin(), dots.begin() + static_cast<std::ptrdiff_t>(video::kDotsW) * video::kDotsH);
    useImage_ = true;
    monoDotsValid_ = true;
    ++pageVersion_;
}

void GameWindow::setGamepad(GamepadHub* hub) {
    pad_ = hub;
    applyLightConfig();
}

void GameWindow::applyLightConfig() {
    if (pad_) pad_->lightConfig(lightbarAtomic_.load(), colour_ == ColourMode::NativeMono);
}

void GameWindow::setLightbar(LightbarLevel l) {
    lightbarAtomic_ = l;
    settings_.lightbar = l;
    saveSettings();
    applyLightConfig();   // (the light changes at once: that is the test)
}

void GameWindow::setColourMode(ColourMode m) {
    colour_ = m;
    settings_.colourMode = m;
    applyLightConfig();   // (Native Black & White: the light shows the phosphor's shades)
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    saveSettings();
}

void GameWindow::setVibration(VibrationLevel l) {
    vibrationAtomic_ = l;
    settings_.vibration = l;
    saveSettings();
    vibrate(RumbleEvent::Test);   // the player feels the new level at once
}

void GameWindow::vibrate(RumbleEvent e) {
    if (!pad_) return;
    const VibrationLevel l = vibrationAtomic_.load();
    if (l == VibrationLevel::Off) {
        pad_->stopRumble();
        return;
    }
    pad_->rumble(rumbleFor(e, l));
}

void GameWindow::setFps(FpsMode m) {
    fps_ = m;
    fpsAtomic_ = m;
    settings_.fps = m;
    saveSettings();
}

GameWindow::FrameStats GameWindow::frameStats() const {
    FrameStats s;
    s.frames = frames_.load();
    if (intervals_ > 0) {
        s.meanMs = sumMs_ / static_cast<double>(intervals_);
        s.maxMs = maxMs_;
        s.drawMs = drawSumMs_ / static_cast<double>(intervals_);
        s.presentMs = presentSumMs_ / static_cast<double>(intervals_);
        const double var = sumSqMs_ / static_cast<double>(intervals_) - s.meanMs * s.meanMs;
        s.deviationMs = var > 0 ? std::sqrt(var) : 0;
    }
    return s;
}

void GameWindow::resetFrameStats() {
    frames_ = 0;
    lastFrameNs_ = 0;
    sumMs_ = sumSqMs_ = maxMs_ = 0;
    drawSumMs_ = presentSumMs_ = 0;
    intervals_ = 0;
}

void GameWindow::setCrt(const CrtFilter& f) {
    crt_ = f;
    settings_.crt = f;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    saveSettings();
}

void GameWindow::stepCrtOption(CrtOption o, int dir) {
    CrtFilter f = crt_;
    crtStep(f, o, dir);
    setCrt(f);
}

std::optional<std::uint8_t> GameWindow::popKey() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (keys_.empty()) return std::nullopt;
    const std::uint8_t k = keys_.front();
    keys_.pop_front();
    return k;
}

std::optional<GameWindow::PadPress> GameWindow::popPadPress() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (padQueue_.empty()) return std::nullopt;
    const PadPress p = padQueue_.front();
    padQueue_.pop_front();
    return p;
}

// The controller, once for every tick of the pad timer. Menu button: opens the pause menu in a game and closes it again. Menu open: the D-pad or stick moves (and repeats while held), confirm
// selects, back goes back. Menu not allowed (the boot menus, the attract loop, the prompts): the presses wait for the program (popPadPress).
void GameWindow::pollPad() {
    if (!pad_) return;
    const PadState st = pad_->state();
    const PadState prev = prevPad_;
    prevPad_ = st;
    if (st.kind == PadKind::None && prev.kind != PadKind::None) pauseByItself();   // the controller was pulled out: the game waits
    if (st.kind != PadKind::None && st.anyInput) inputDevice_ = st.kind == PadKind::XInput ? 1 : 2;
    menu_.setInUseDevice(inputDevice_.load());
    if (st.kind == PadKind::None || (st.kind != prev.kind && prev.kind == PadKind::None && st.anyInput)) {   // (a controller that has just appeared with a button held does not press anything)
        if (st.kind == PadKind::None) return;
        prevPad_ = st;
        return;
    }
    const auto nowMs = static_cast<std::int64_t>(GetTickCount64());
    const bool menuEdge = st.menu && !prev.menu, confirmEdge = st.confirm && !prev.confirm, backEdge = st.back && !prev.back;
    if (menuAllowed_.load()) {
        if (menuEdge) {
            if (menu_.open()) menu_.hide();
            else menuKey(VK_ESCAPE);
            menuChanged();
            return;
        }
        if (!menu_.open()) return;
        const bool held[4] = {st.up, st.down, st.left, st.right};
        const bool was[4] = {prev.up, prev.down, prev.left, prev.right};
        const PauseMenu::Key keys[4] = {PauseMenu::Key::Up, PauseMenu::Key::Down, PauseMenu::Key::Left, PauseMenu::Key::Right};
        for (int i = 0; i < 4; ++i) {
            if (!held[i]) continue;
            if (!was[i]) {
                padRepeatAtMs_[i] = nowMs + 380;
            } else if (nowMs >= padRepeatAtMs_[i]) {
                padRepeatAtMs_[i] = nowMs + 130;
            } else {
                continue;
            }
            menuAction(menu_.key(keys[i]));
        }
        if (confirmEdge) menuAction(menu_.key(PauseMenu::Key::Select));
        if (backEdge) menuAction(menu_.key(PauseMenu::Key::Back));
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto push = [&](PadPress p) {
        if (padQueue_.size() < 16) padQueue_.push_back(p);
    };
    if (confirmEdge) push(PadPress::Confirm);
    if (backEdge) push(PadPress::Back);
    if (st.up && !prev.up) push(PadPress::Up);
    if (st.down && !prev.down) push(PadPress::Down);
    if (st.left && !prev.left) push(PadPress::Left);
    if (st.right && !prev.right) push(PadPress::Right);
}

void GameWindow::pushKey(std::uint8_t code) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (keys_.size() < kMaxQueuedKeys) keys_.push_back(code);
}

int GameWindow::effectiveScale() const noexcept {
    if (!hwnd_) return scale_;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    return std::max(1, viewportFor(static_cast<int>(rc.right - rc.left), static_cast<int>(rc.bottom - rc.top)).scale);
}

LONG GameWindow::windowedStyle() const {
    // framed: the normal Windows window. bare: no title bar, no frame drawn (WM_NCCALCSIZE gives the whole window to the picture), but WS_THICKFRAME stays so that Windows still lets
    // the edges resize it and keeps the shadow; no maximize button (nothing to click it with)
    return static_cast<LONG>(borders_ ? WS_OVERLAPPEDWINDOW : (WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU));
}

RECT GameWindow::outerRect(int x, int y, int w, int h) const {
    RECT r{x, y, x + w, y + h};
    if (borders_) AdjustWindowRectExForDpi(&r, static_cast<DWORD>(windowedStyle()), FALSE, 0, dpi());
    return r;
}

LRESULT GameWindow::hitTest(LPARAM lp) {
    // borderless windowed mode only: the frame is not drawn, so the edges are found here; everywhere else the picture area moves the window when dragged
    const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    RECT r{};
    GetWindowRect(hwnd_, &r);
    if (!IsZoomed(hwnd_)) {
        const int b = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi()) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi());
        const bool left = p.x < r.left + b, right = p.x >= r.right - b, top = p.y < r.top + b, bottom = p.y >= r.bottom - b;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }
    return HTCAPTION;
}

void GameWindow::setBorders(bool on) {
    if (!hwnd_ || on == borders_) return;
    if (fullscreen_) {   // applies when leaving full screen
        borders_ = on;
        saveSettings();
        return;
    }
    const bool wasZoomed = IsZoomed(hwnd_) != FALSE;   // a maximised window stays maximised (it is restored for the change, then maximised again)
    if (wasZoomed) ShowWindow(hwnd_, SW_RESTORE);
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    POINT origin{0, 0};
    ClientToScreen(hwnd_, &origin);
    const bool visible = (GetWindowLongW(hwnd_, GWL_STYLE) & WS_VISIBLE) != 0;
    borders_ = on;
    SetWindowLongW(hwnd_, GWL_STYLE, windowedStyle() | (visible ? static_cast<LONG>(WS_VISIBLE) : 0));
    // the picture stays exactly where it is; only if the frame makes the window larger than the monitor's work area (a picture area that filled it) the picture area gives way
    int cw = static_cast<int>(cr.right), ch = static_cast<int>(cr.bottom);
    RECT r = outerRect(origin.x, origin.y, cw, ch);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    const int overW = std::max(0, static_cast<int>(r.right - r.left) - static_cast<int>(mi.rcWork.right - mi.rcWork.left));
    const int overH = std::max(0, static_cast<int>(r.bottom - r.top) - static_cast<int>(mi.rcWork.bottom - mi.rcWork.top));
    if (overW > 0 || overH > 0) {
        cw = std::max(kMinClientW, cw - overW);
        ch = std::max(kMinClientH, ch - overH);
        r = outerRect(origin.x, origin.y, cw, ch);
    }
    int dx = 0, dy = 0;   // and the window is brought back onto the monitor if the frame pushed it over an edge
    if (r.right > mi.rcWork.right) dx = static_cast<int>(mi.rcWork.right - r.right);
    if (r.bottom > mi.rcWork.bottom) dy = static_cast<int>(mi.rcWork.bottom - r.bottom);
    if (r.left + dx < mi.rcWork.left) dx = static_cast<int>(mi.rcWork.left - r.left);
    if (r.top + dy < mi.rcWork.top) dy = static_cast<int>(mi.rcWork.top - r.top);
    SetWindowPos(hwnd_, nullptr, r.left + dx, r.top + dy, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (wasZoomed) ShowWindow(hwnd_, SW_MAXIMIZE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    saveSettings();
}

UINT GameWindow::dpi() const {
    const UINT d = hwnd_ ? GetDpiForWindow(hwnd_) : 0;
    return d != 0 ? d : 96;
}

void GameWindow::fitToMonitor() {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    SetWindowPos(hwnd_, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void GameWindow::setBackground(Background b) {
    background_ = b;
    settings_.background = b;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    saveSettings();
}

void GameWindow::setDesktopState(const FrameState& st) {
    desk_ = st;
    settings_.desktopScale = st.scale;
    settings_.desktopX = st.offX;
    settings_.desktopY = st.offY;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    saveSettings();
}

bool GameWindow::deskMouse(UINT msg, WPARAM /*wp*/, LPARAM lp) {
    if (background_ != Background::Desktop || !hwnd_) return false;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const int cw = static_cast<int>(rc.right), ch = static_cast<int>(rc.bottom);
    const int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
    const Viewport vp = viewportFor(cw, ch);
    if (vp.scale < 1) return false;
    if (msg == WM_LBUTTONDOWN) {
        const DeskHit hit = desktopHit(vp, mx, my, menu_.open());
        if (hit == DeskHit::None) return false;
        if (hit == DeskHit::Zoom) {   // fit to the largest size, centred
            FrameState st;
            setDesktopState(st);
            return true;
        }
        dragKind_ = hit;
        dragFrom_ = POINT{mx, my};
        dragStart_ = vp;
        SetCapture(hwnd_);
        return true;
    }
    if (dragKind_ == DeskHit::None) return false;
    if (msg == WM_MOUSEMOVE) {
        const int fit = framedMaxScale(Background::Desktop, cw, ch);
        if (dragKind_ == DeskHit::Move) {   // the picture's top left follows the mouse
            const int s = dragStart_.scale;
            desk_ = desktopStateFor(cw, ch, s, dragStart_.x + (mx - dragFrom_.x), dragStart_.y + (my - dragFrom_.y), desk_.scale);
            if (desk_.scale == 0 && s < fit) desk_.scale = s;
        } else {   // resize: the nearest whole scale for the mouse, the top left stays where it is
            const double wantW = static_cast<double>(dragStart_.w + (mx - dragFrom_.x)) / kGameW, wantH = static_cast<double>(dragStart_.h + (my - dragFrom_.y)) / kGameH;
            const int s = std::clamp(static_cast<int>(std::lround((wantW + wantH) / 2.0)), 1, std::max(1, fit));
            desk_ = desktopStateFor(cw, ch, s, dragStart_.x, dragStart_.y, s >= fit ? 0 : s);
        }
        settings_.desktopScale = desk_.scale;
        settings_.desktopX = desk_.offX;
        settings_.desktopY = desk_.offY;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (msg == WM_LBUTTONUP) {
        dragKind_ = DeskHit::None;
        ReleaseCapture();
        // the window's place as it has really been drawn (kept inside the window), written to the settings
        const Viewport now = viewportFor(cw, ch);
        desk_ = desktopStateFor(cw, ch, now.scale, now.x, now.y, desk_.scale);
        setDesktopState(desk_);
        return true;
    }
    return false;
}

void GameWindow::cycleBackground(int dir) { setBackground(nextBackground(background_, dir)); }

void GameWindow::applyWindowedSize() {
    if (IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    const RECT r = outerRect(0, 0, kW * scale_, kH * scale_);
    SetWindowPos(hwnd_, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    scalePending_ = false;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool GameWindow::setScale(int scale) {
    if (!hwnd_ || scale < 1 || scale > 8) return false;
    scale_ = scale;
    if (!fullscreen_) applyWindowedSize();
    else scalePending_ = true;   // the picture is as large as the screen allows in full screen; the window gets this size when it comes back
    return true;
}

void GameWindow::setFullscreen(bool on) {
    setDisplayMode(on ? DisplayMode::Borderless : DisplayMode::Windowed);
}

void GameWindow::rememberWindowRect() {
    if (!hwnd_ || fullscreen_ || IsIconic(hwnd_) || IsZoomed(hwnd_)) return;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    POINT o{0, 0};
    ClientToScreen(hwnd_, &o);
    if (cr.right < 1 || cr.bottom < 1) return;
    settings_.hasWindowRect = true;
    settings_.windowX = o.x;
    settings_.windowY = o.y;
    settings_.windowW = cr.right;
    settings_.windowH = cr.bottom;
}

const Settings& GameWindow::settings() {
    settings_.displayMode = wantedMode_;
    settings_.background = background_;
    settings_.colourMode = colour_;
    settings_.vibration = vibrationAtomic_.load();
    settings_.lightbar = lightbarAtomic_.load();
    settings_.crt = crt_;
    settings_.fps = fps_;
    settings_.desktopScale = desk_.scale;
    settings_.desktopX = desk_.offX;
    settings_.desktopY = desk_.offY;
    rememberWindowRect();
    return settings_;
}

void GameWindow::saveSettings() {
    if (store_) store_->save(settings());
}

void GameWindow::logLine(const std::string& text) {
    if (logPath_.empty()) return;
    std::lock_guard<std::mutex> lock(logMutex_);
    std::ofstream f{std::filesystem::path(logPath_), std::ios::app};
    f << text << "\n";
}

void GameWindow::logMode(const char* what) {
    if (logPath_.empty()) return;
    std::ofstream f{std::filesystem::path(logPath_), std::ios::app};
    RECT cr{};
    if (hwnd_) GetClientRect(hwnd_, &cr);
    f << what << ": mode=" << displayModeKey(mode_) << " client=" << cr.right << "x" << cr.bottom << " renderer=" << (d3d_ ? (d3d_->software() ? "warp" : "hardware") : "gdi") << "\n";
}

GameWindow::RenderInfo GameWindow::renderInfo() const {
    RenderInfo r;
    if (!hwnd_) return r;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    r.displayW = cr.right;
    r.displayH = cr.bottom;
    r.viewport = viewportFor(r.displayW, r.displayH);
    return r;
}

bool GameWindow::resolutionFits(int w, int h) const {
    if (!hwnd_ || w < kMinClientW || h < kMinClientH) return false;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) return false;
    const RECT outer = outerRect(0, 0, w, h);
    return outer.right - outer.left <= mi.rcWork.right - mi.rcWork.left && outer.bottom - outer.top <= mi.rcWork.bottom - mi.rcWork.top;
}

bool GameWindow::setResolution(int w, int h) {
    if (!hwnd_ || fullscreen_ || !resolutionFits(w, h)) return false;
    if (IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    POINT o{0, 0};
    ClientToScreen(hwnd_, &o);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    // the new picture area is centred on the old one, and the whole window is kept on the monitor
    RECT r = outerRect(o.x + cr.right / 2 - w / 2, o.y + cr.bottom / 2 - h / 2, w, h);
    int dx = 0, dy = 0;
    if (r.right > mi.rcWork.right) dx = mi.rcWork.right - r.right;
    if (r.bottom > mi.rcWork.bottom) dy = mi.rcWork.bottom - r.bottom;
    if (r.left + dx < mi.rcWork.left) dx = mi.rcWork.left - r.left;
    if (r.top + dy < mi.rcWork.top) dy = mi.rcWork.top - r.top;
    SetWindowPos(hwnd_, nullptr, r.left + dx, r.top + dy, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    rememberWindowRect();
    saveSettings();
    logMode("resolution");
    return true;
}

void GameWindow::cycleResolution(int dir) {
    if (!hwnd_ || fullscreen_) return;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    const int next = nextResolution(resolutionIndex(cr.right, cr.bottom), dir, [&](int i) { return resolutionFits(kResolutions[i].w, kResolutions[i].h); });
    if (next >= 0) setResolution(kResolutions[next].w, kResolutions[next].h);
}

void GameWindow::setDisplayMode(DisplayMode m) {
    if (!hwnd_) return;
    if (m == DisplayMode::Windowed) {
        if (fullscreen_) applyFullscreenWindow(false);
        mode_ = DisplayMode::Windowed;
    } else {
        if (!fullscreen_) applyFullscreenWindow(true);
        mode_ = DisplayMode::Borderless;
    }
    wantedMode_ = mode_;
    saveSettings();
    logMode("set");
}

void GameWindow::attachSettings(SettingsStore* store, const Settings& initial) {
    store_ = store;
    settings_ = initial;
    muted_ = muted_ || initial.mute;   // (--mute stays off whatever the file says)
    volume_ = initial.volume;
    fill_ = initial.fill;
    soundFilter_ = initial.soundFilter;
    wantedMode_ = initial.displayMode;
    background_ = initial.background;
    colour_ = initial.colourMode;
    vibrationAtomic_ = initial.vibration;
    lightbarAtomic_ = initial.lightbar;
    applyLightConfig();
    crt_ = initial.crt;
    fps_ = FpsMode::Native;   // the only picture rate: the original's (the other FPS settings were removed; an old settings file's fps key is ignored)
    fpsAtomic_ = FpsMode::Native;
    desk_.scale = initial.desktopScale;
    desk_.offX = initial.desktopX;
    desk_.offY = initial.desktopY;
    if (!hwnd_) return;
    // the frame setting and the window as the user left it
    if (initial.hasWindowRect) {
        // never put the window where it cannot be reached: it must overlap a monitor, and it is cut to the monitor's work area
        int cw = std::max(initial.windowW, kMinClientW), ch = std::max(initial.windowH, kMinClientH);
        RECT want{initial.windowX, initial.windowY, initial.windowX + cw, initial.windowY + ch};
        HMONITOR mon = MonitorFromRect(&want, MONITOR_DEFAULTTONULL);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!mon) mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        GetMonitorInfoW(mon, &mi);
        const int maxW = mi.rcWork.right - mi.rcWork.left, maxH = mi.rcWork.bottom - mi.rcWork.top;
        const RECT frame = outerRect(0, 0, cw, ch);
        cw = std::min(cw, std::max(kMinClientW, cw - std::max(0, static_cast<int>(frame.right - frame.left) - maxW)));
        ch = std::min(ch, std::max(kMinClientH, ch - std::max(0, static_cast<int>(frame.bottom - frame.top) - maxH)));
        int x = initial.windowX, y = initial.windowY;
        if (!MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) {   // on no monitor any more: centred on the primary one
            x = mi.rcWork.left + (maxW - cw) / 2;
            y = mi.rcWork.top + (maxH - ch) / 2;
        }
        const RECT r = outerRect(x, y, cw, ch);
        SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    rememberWindowRect();
    // the display mode
    setDisplayMode(initial.displayMode);
}

void GameWindow::applyFullscreenWindow(bool on) {
    if (!hwnd_ || on == fullscreen_) return;
    if (on) {
        rememberWindowRect();
        fullscreen_ = true;   // from here on the window's size is the monitor's, not the user's
        saved_.length = sizeof(saved_);
        GetWindowPlacement(hwnd_, &saved_);
        savedStyle_ = GetWindowLongW(hwnd_, GWL_STYLE);
        savedZoomed_ = IsZoomed(hwnd_) != FALSE;
        RECT cr{};
        GetClientRect(hwnd_, &cr);
        savedClientOrigin_ = POINT{0, 0};
        ClientToScreen(hwnd_, &savedClientOrigin_);
        savedClientSize_ = SIZE{cr.right, cr.bottom};
        SetWindowLongW(hwnd_, GWL_STYLE, static_cast<LONG>(WS_POPUP) | (savedStyle_ & WS_VISIBLE));   // WS_VISIBLE must be kept: without it the window disappears (black screen)
        fitToMonitor();
        fullscreen_ = true;
    } else {
        fullscreen_ = false;
        SetWindowLongW(hwnd_, GWL_STYLE, windowedStyle() | (savedStyle_ & WS_VISIBLE));   // the border setting may have been changed meanwhile
        if (savedZoomed_ && borders_) {   // it was maximised: back to maximised
            SetWindowPlacement(hwnd_, &saved_);
            SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        } else {   // the window as it was: the same picture area at the same place (or the scale asked for in full screen)
            const int cw = scalePending_ ? kW * scale_ : static_cast<int>(savedClientSize_.cx), ch = scalePending_ ? kH * scale_ : static_cast<int>(savedClientSize_.cy);
            const RECT r = outerRect(savedClientOrigin_.x, savedClientOrigin_.y, cw, ch);
            SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        scalePending_ = false;
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
}

bool GameWindow::handleHotkey(unsigned vk, bool ctrl, bool alt) {
    if (vk == VK_F11 || (alt && vk == VK_RETURN)) {
        setDisplayMode(mode_ == DisplayMode::Windowed ? DisplayMode::Borderless : DisplayMode::Windowed);
        return true;
    }
    if (ctrl && (vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS || vk == VK_SUBTRACT)) {
        // one step up or down from the picture's present whole-number scale (a window resized freely is stepped from where it is)
        int base = scale_;
        if (hwnd_ && !fullscreen_) {
            RECT cr{};
            GetClientRect(hwnd_, &cr);
            const bool preset = cr.right == kW * scale_ && cr.bottom == kH * scale_;
            if (!preset) base = std::max(1, viewportFor(static_cast<int>(cr.right), static_cast<int>(cr.bottom)).scale);
        }
        setScale(base + ((vk == VK_OEM_PLUS || vk == VK_ADD) ? 1 : -1));
        return true;
    }
    if (vk == VK_F9) {
        toggleMute();
        return true;
    }
    return false;
}

void GameWindow::currentPixels(std::uint32_t* out, double glowDtSeconds) {
    std::array<std::uint32_t, kW * kH> pixels{};
    hires::Page copy;
    bool image = false, haveDots = false;
    std::vector<std::uint8_t> dots;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        image = useImage_ && image_.size() >= pixels.size();
        if (image) std::copy(image_.begin(), image_.begin() + static_cast<std::ptrdiff_t>(pixels.size()), pixels.begin());
        else copy = page_;
        if (image && monoDotsValid_ && colour_ == ColourMode::NativeMono) {
            haveDots = true;
            dots = monoDots_;
        }
        paintedVersion_ = pageVersion_;
    }
    if (!image) video::renderArgb(copy, pixels);
    if (colour_ == ColourMode::NativeMono) {   // the picture as a monochrome monitor shows it: from the dots, not from the colours
        std::vector<std::uint8_t> level(static_cast<std::size_t>(video::kDotsW) * video::kDotsH);
        if (!haveDots) {
            dots.assign(level.size(), 0);
            if (image) video::argbDots(pixels, dots);
            else video::hiresDots(copy, dots);
        }
        video::levelsFromDots(dots, level);
        mono560_.resize(level.size());
        video::phosphorImage(level, mono560_);
        video::phosphorImage280(level, pixels);   // the normal-size picture of the same thing, for the glow and the frame's edge colours
    }
    if (crt_.afterglow > 0) {   // the phosphor's persistence: the old picture fades instead of vanishing (per colour channel, over time)
        const float f = std::pow(crtAfterglowDecay(crt_.afterglow), static_cast<float>(std::min(glowDtSeconds, 0.25) * 60.0));
        bool trail = applyAfterglow(trailPrev_, pixels.data(), pixels.size(), f);
        if (colour_ == ColourMode::NativeMono) trail = applyAfterglow(trailPrevMono_, mono560_.data(), mono560_.size(), f) || trail;
        else trailPrevMono_.clear();
        afterglowBusy_ = trail;
    } else {
        trailPrev_.clear();
        trailPrevMono_.clear();
        afterglowBusy_ = false;
    }
    if (background_ == Background::AmbientGlow) {   // the backdrop of the ambient glow: from the game's own picture, before the menu is put over it (only worked out while it is shown: it is the dearest part of a picture)
        glow_.update(pixels.data(), glowStale_ ? 1e9 : glowDtSeconds, GlowField::kBlurRadius);
        glow_.updateEdges(pixels.data());
        glowStale_ = false;
    } else {
        glowStale_ = true;   // the next time it is shown it starts from the picture of that moment
    }
    if (menu_.open()) {   // the game dimmed to a quarter, the menu panel in black with white text
        std::vector<std::uint8_t> lit;
        PauseMenu::View view;
        view.displayMode = mode_;
        view.pauseWhenLeft = settings_.pauseWhenLeft;
        view.frameCounter = settings_.frameCounter;
        view.volume = volume_.load();
        view.mute = muted_;
        view.fill = fill_;
        view.soundFilter = soundFilter_.load();
        view.background = background_;
        view.colourMode = colour_;
        view.vibration = vibrationAtomic_.load();
        view.lightbar = lightbarAtomic_.load();
        view.crt = crt_;
        view.keys = settings_.keys;
        view.fps = fps_;
        view.achievements = book_ ? book_->mask() : 0;
        if (book_) view.stats = book_->stats();
        {
            const RenderInfo ri = renderInfo();
            view.resolution = fullscreen_ ? std::to_string(ri.displayW) + "X" + std::to_string(ri.displayH) : resolutionLabel(ri.displayW, ri.displayH);
        }
        menu_.render(font_, view, lit);
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                std::uint32_t& p = pixels[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)];
                const bool inPanel = x >= PauseMenu::kPanelX && x < PauseMenu::kPanelX + PauseMenu::kPanelW && y >= PauseMenu::kPanelY && y < PauseMenu::kPanelY + PauseMenu::kPanelH;
                if (inPanel) p = lit[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] ? 0xFFFFFFFFu : 0xFF000000u;
                else p = ((p & 0x00FCFCFCu) >> 2) | 0xFF000000u;
                if (colour_ == ColourMode::NativeMono) {   // the same on the monochrome picture (two dot positions per game pixel), the panel text in the phosphor's green
                    for (int k = 0; k < 2; ++k) {
                        std::uint32_t& m = mono560_[static_cast<std::size_t>(y) * video::kDotsW + static_cast<std::size_t>(2 * x + k)];
                        if (inPanel) m = lit[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] ? video::phosphorArgb(255) : 0xFF000000u;
                        else m = ((m & 0x00FCFCFCu) >> 2) | 0xFF000000u;
                    }
                }
            }
    }
    if (book_) {   // the pop-up of an achievement just unlocked: a box at the top of the picture, over the game and over the menu
        std::int64_t age = 0;
        if (const auto t = book_->toast(static_cast<std::int64_t>(GetTickCount64()), &age)) {
            std::vector<std::uint8_t> lit;
            PauseMenu::renderToast(font_, *t, lit);
            for (int y = PauseMenu::kToastY; y < PauseMenu::kToastY + PauseMenu::kToastH; ++y)
                for (int x = PauseMenu::kToastX; x < PauseMenu::kToastX + PauseMenu::kToastW; ++x) {
                    const bool on = lit[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] != 0;
                    pixels[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] = on ? 0xFFFFFFFFu : 0xFF000000u;
                    if (colour_ == ColourMode::NativeMono)
                        for (int k = 0; k < 2; ++k) mono560_[static_cast<std::size_t>(y) * video::kDotsW + static_cast<std::size_t>(2 * x + k)] = on ? video::phosphorArgb(255) : 0xFF000000u;
                }
        }
    }
    if (settings_.frameCounter) {   // P11: the pictures shown in the last second, top left, over everything
        const std::int64_t nowC = nowNsQpc();
        const unsigned long long shown = frames_.load();
        if (counterT_ == 0 || shown < counterN_) {
            counterT_ = nowC;
            counterN_ = shown;
        } else if (nowC - counterT_ >= 1'000'000'000) {
            counterPps_ = static_cast<int>((static_cast<double>(shown - counterN_) * 1e9 / static_cast<double>(nowC - counterT_)) + 0.5);
            counterT_ = nowC;
            counterN_ = shown;
        }
        std::vector<std::uint8_t> lit;
        PauseMenu::renderCounter(font_, counterPps_, lit);
        for (int y = 0; y < PauseMenu::kCounterH; ++y)
            for (int x = 0; x < PauseMenu::kCounterW; ++x) {
                const bool on = lit[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] != 0;
                pixels[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] = on ? 0xFFFFFFFFu : 0xFF000000u;
                if (colour_ == ColourMode::NativeMono)
                    for (int k = 0; k < 2; ++k) mono560_[static_cast<std::size_t>(y) * video::kDotsW + static_cast<std::size_t>(2 * x + k)] = on ? video::phosphorArgb(255) : 0xFF000000u;
            }
    } else {
        counterT_ = 0;
    }
    crtDraw_ = crt_;
    if (colour_ == ColourMode::NativeMono) crtDraw_.blend = 0;   // colour blending is about colours: the one phosphor colour has nothing to blend
    std::copy(pixels.begin(), pixels.end(), out);
}

void GameWindow::menuChanged() {
    menuOpen_ = menu_.open();
    if (pad_) pad_->lightPaused(menuOpen_);   // the pause menu: the light is dim
    if (menuOpen_ && menu_.page() == PauseMenu::Page::Main && pad_) pad_->stopRumble();   // (the game stands still behind the menu: its pattern ends)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++pageVersion_;   // the refresh timer repaints
    }
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void GameWindow::menuAction(PauseMenu::Action a) {
    switch (a) {
    case PauseMenu::Action::Resume: break;   // the menu hid itself
    case PauseMenu::Action::NewGame: newGameRequest_.store(true); break;   // the menu hid itself; the game thread ends the game
    case PauseMenu::Action::ToggleFrameCounter:
        settings_.frameCounter = !settings_.frameCounter;
        saveSettings();
        break;
    case PauseMenu::Action::TogglePauseWhenLeft:
        settings_.pauseWhenLeft = !settings_.pauseWhenLeft;
        saveSettings();
        break;
    case PauseMenu::Action::NextVolume: stepVolume(1); break;
    case PauseMenu::Action::PreviousVolume: stepVolume(-1); break;
    case PauseMenu::Action::ToggleMute: toggleMute(); break;
    case PauseMenu::Action::ToggleScaling: toggleScaling(); break;
    case PauseMenu::Action::NextSoundFilter: stepSoundFilter(1); break;
    case PauseMenu::Action::PreviousSoundFilter: stepSoundFilter(-1); break;
    case PauseMenu::Action::NextDisplayMode:
    case PauseMenu::Action::PreviousDisplayMode:   // two modes: next and previous are the same
        setDisplayMode(mode_ == DisplayMode::Windowed ? DisplayMode::Borderless : DisplayMode::Windowed);
        break;
    case PauseMenu::Action::NextVibration: cycleVibration(1); break;
    case PauseMenu::Action::PreviousVibration: cycleVibration(-1); break;
    case PauseMenu::Action::NextLightbar: cycleLightbar(1); break;
    case PauseMenu::Action::PreviousLightbar: cycleLightbar(-1); break;
    case PauseMenu::Action::NextColourMode: cycleColourMode(1); break;
    case PauseMenu::Action::PreviousColourMode: cycleColourMode(-1); break;
    case PauseMenu::Action::NextCrtPreset: stepCrtPreset(1); break;
    case PauseMenu::Action::PreviousCrtPreset: stepCrtPreset(-1); break;
    case PauseMenu::Action::CrtOptionStep: stepCrtOption(menu_.crtOption(), menu_.crtDir()); break;
    case PauseMenu::Action::NextBackground: cycleBackground(1); break;
    case PauseMenu::Action::PreviousBackground: cycleBackground(-1); break;
    case PauseMenu::Action::NextResolution: cycleResolution(1); break;
    case PauseMenu::Action::PreviousResolution: cycleResolution(-1); break;
    case PauseMenu::Action::ResetAchievements:
        if (book_) book_->reset();
        break;
    case PauseMenu::Action::RestoreDefaults: restoreDefaults(); break;
    case PauseMenu::Action::BindKey:
        bindKey(settings_.keys, menu_.keyDirection(), menu_.keySlot(), menu_.capturedKey());
        saveSettings();
        break;
    case PauseMenu::Action::ResetKeys:
        settings_.keys = KeyBindings{};
        saveSettings();
        break;
    case PauseMenu::Action::Quit: close(); break;   // the normal way out: the window closes, the game threads end, everything is released in order
    case PauseMenu::Action::None: break;
    }
    menuChanged();
}

// Pause menu > Restore Defaults: every setting the menu has goes back to the program's first-start value (Settings{}). The window's own size and place, the
// desktop window of the Apple II artwork and the achievements are not touched.
void GameWindow::restoreDefaults() {
    const Settings d;
    setDisplayMode(d.displayMode);
    setBorders(true);   // (the window always has its title bar and frame; only the tests take them away)
    setBackground(d.background);
    setColourMode(d.colourMode);
    setCrt(d.crt);
    setLightbar(d.lightbar);
    setVibration(d.vibration);
    setFps(d.fps);
    settings_.pauseWhenLeft = d.pauseWhenLeft;
    settings_.frameCounter = d.frameCounter;
    volume_ = d.volume;
    settings_.volume = d.volume;
    muted_ = d.mute;
    fill_ = d.fill;
    settings_.fill = d.fill;
    settings_.mute = d.mute;
    soundFilter_ = d.soundFilter;
    settings_.soundFilter = d.soundFilter;
    saveSettings();
}

void GameWindow::toggleMute() {
    muted_ = !muted_;
    settings_.mute = muted_;
    saveSettings();
}

void GameWindow::toggleScaling() {
    fill_ = !fill_;
    settings_.fill = fill_;
    saveSettings();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void GameWindow::stepSoundFilter(int dir) {
    soundFilter_ = (soundFilter_.load() + (dir < 0 ? 2 : 1)) % 3;
    settings_.soundFilter = soundFilter_.load();
    saveSettings();
}

void GameWindow::stepVolume(int dir) {   // 0 to 100 % in tenths, going round at the ends like the other entries
    volume_ = (volume_.load() + (dir < 0 ? 10 : 1)) % 11;
    settings_.volume = volume_.load();
    saveSettings();
}

void GameWindow::pauseByItself() {
    if (!menuAllowed_.load() || menu_.open()) return;
    menu_.show();
    menuChanged();
}

bool GameWindow::menuKey(unsigned vk) {
    if (!menuAllowed_.load()) {   // no game is running: no menu, and Esc is not an Apple II key any more either
        if (menu_.open()) {
            menu_.hide();
            menuChanged();
        }
        return vk == VK_ESCAPE;
    }
    if (vk == VK_ESCAPE) {
        if (!menu_.open()) menu_.show();
        else menuAction(menu_.key(PauseMenu::Key::Back));
        menuChanged();
        return true;
    }
    if (!menu_.open()) return false;
    if (menu_.capturing()) {   // the Change keys page waits for a key: this one is for it
        menuAction(menu_.capture(vk));
        return true;
    }
    switch (vk) {
    case VK_UP: menuAction(menu_.key(PauseMenu::Key::Up)); break;
    case VK_DOWN: menuAction(menu_.key(PauseMenu::Key::Down)); break;
    case VK_LEFT: menuAction(menu_.key(PauseMenu::Key::Left)); break;
    case VK_RIGHT: menuAction(menu_.key(PauseMenu::Key::Right)); break;
    case VK_RETURN:
    case VK_SPACE: menuAction(menu_.key(PauseMenu::Key::Select)); break;
    default: break;   // every other key is for nobody while the menu is open: the game must not see it
    }
    return true;
}

bool GameWindow::pictureCoords(LPARAM lp, int& px, int& py) const {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const Viewport vp = viewportFor(static_cast<int>(rc.right), static_cast<int>(rc.bottom));
    const int x = GET_X_LPARAM(lp) - vp.x, y = GET_Y_LPARAM(lp) - vp.y;
    if (vp.empty() || x < 0 || y < 0 || x >= vp.w || y >= vp.h) return false;
    px = x * kW / vp.w;
    py = y * kH / vp.h;
    return true;
}

D3dRenderer::BackgroundFrame GameWindow::backgroundFrame(int cw, int ch, const Viewport& vp) {
    D3dRenderer::BackgroundFrame bf;
    bf.kind = background_;
    bf.backdropBgra = glow_.backdropBytes().data();
    bf.edgeBgra = glow_.edgeBytes().data();
    if (hasFrame(background_) && !vp.empty()) {   // the bezel / desktop picture: drawn again only when the window, the picture's place or the font changed
        const bool monoDesktop = colour_ == ColourMode::NativeMono && background_ == Background::Desktop;   // the bezel is a plastic monitor: it stays as it is
        const ArtKey key{background_, cw, ch, vp.x, vp.y, vp.scale, vp.w, font_.loaded, monoDesktop};
        if (!(key == artKey_)) {
            ArtInput in;
            in.kind = background_;
            in.width = cw;
            in.height = ch;
            in.viewport = vp;
            in.font = font_.loaded ? &font_ : nullptr;
            in.monochrome = monoDesktop;
            if (renderBackgroundArt(in, art_)) {
                artKey_ = key;
                ++artVersion_;
            }
        }
        if (artKey_ == key) {
            bf.artArgb = art_.data();
            bf.artVersion = artVersion_;
            bf.artWidth = cw;
            bf.artHeight = ch;
        }
    }
    return bf;
}

bool GameWindow::captureFrame(std::vector<std::uint32_t>& argb, int& w, int& h) {
    if (!d3d_ || !hwnd_) return false;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    d3d_->resize(static_cast<int>(rc.right), static_cast<int>(rc.bottom));
    std::array<std::uint32_t, kW * kH> pixels{};
    currentPixels(pixels.data(), 1e9);   // a test frame: the glow takes the picture as it is, no smoothing in time
    const Viewport vp = viewportFor(d3d_->width(), d3d_->height());
    smoothActive_ = fps_ != FpsMode::Native && !menu_.open() && crt_.afterglow == 0 && buildSmooth(testClockNs_ != 0 ? testClockNs_ : nowNsQpc());
    if (smoothActive_) {
        const bool mono = colour_ == ColourMode::NativeMono;
        if (!d3d_->draw(mono ? pixels.data() : smoothBg_.data(), vp, backgroundFrame(d3d_->width(), d3d_->height(), vp), mono ? smoothBg_.data() : nullptr, &crtDraw_, &spriteDraws_)) return false;
    } else if (!d3d_->draw(pixels.data(), vp, backgroundFrame(d3d_->width(), d3d_->height(), vp), colour_ == ColourMode::NativeMono ? mono560_.data() : nullptr, &crtDraw_)) {
        return false;
    }
    return d3d_->readBack(argb, w, h);
}

namespace {
std::int64_t nowNsQpc() {
    static const double freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<std::int64_t>(static_cast<double>(c.QuadPart) * 1e9 / freq);
}
}  // namespace

namespace {

void monoPicture(const hires::Page& page, std::vector<std::uint32_t>& out560) {   // the monochrome picture of a page: the dots, the phosphor (as currentPixels makes it)
    std::vector<std::uint8_t> dots(static_cast<std::size_t>(video::kDotsW) * video::kDotsH, 0), level(dots.size());
    video::hiresDots(page, dots);
    video::levelsFromDots(dots, level);
    out560.resize(level.size());
    video::phosphorImage(level, out560);
}

}  // namespace

const GameWindow::Conv& GameWindow::converted(const Snap& s, bool mono) {
    for (const Conv& c : convs_)
        if (c.valid && c.seq == s.seq && c.mono == mono) return c;
    Conv& c = convs_[static_cast<std::size_t>(convNext_)];
    convNext_ = (convNext_ + 1) % static_cast<int>(convs_.size());
    c.seq = s.seq;
    c.mono = mono;
    c.valid = true;
    if (mono) {
        monoPicture(s.page, c.comp);
        monoPicture(s.bg, c.bg);
    } else {
        c.comp.assign(static_cast<std::size_t>(kW) * kH, 0);
        c.bg.assign(static_cast<std::size_t>(kW) * kH, 0);
        video::renderArgb(s.page, c.comp);
        video::renderArgb(s.bg, c.bg);
    }
    return c;
}

// The sprite of an actor: the pixels of the picture that differ from the background in the rectangle around the place of its step (see-through elsewhere). At the place of the step it
// reproduces the original's picture exactly (the background plus these pixels is the picture).
void GameWindow::extractSprite(int actor, const Snap& s, const FrameMove& mv, bool mono) {
    const int x = mv.x, y = mv.y;
    SpriteImg& out = sprites_[static_cast<std::size_t>(actor)];
    out.valid = false;
    const Conv& cv = converted(s, mono);
    // the picture this actor's draw makes: the background with this actor alone (another actor near it is not part of this sprite); without it: the whole picture
    std::vector<std::uint32_t> solo;
    if (mv.hasSolo) {
        if (mono) {
            monoPicture(mv.solo, solo);
        } else {
            solo.assign(static_cast<std::size_t>(kW) * kH, 0);
            video::renderArgb(mv.solo, solo);
        }
    }
    const std::vector<std::uint32_t>& comp = mv.hasSolo ? solo : cv.comp;
    // which pixels are the sprite's: the lit pixels of the actor's image drawn alone. (Taking every pixel that differs from the background dragged along the background dots and walls whose
    // colour the sprite's byte changes: they smeared across the maze while the sprite glided.) Without the image: the pixels that differ.
    std::vector<std::uint32_t> mask;
    if (mono) {
        monoPicture(mv.image, mask);
    } else {
        mask.assign(static_cast<std::size_t>(kW) * kH, 0);
        video::renderArgb(mv.image, mask);
    }
    bool anyMask = false;
    for (std::uint32_t p : mask)
        if ((p & 0xFFFFFF) != 0) {
            anyMask = true;
            break;
        }
    const int per = mono ? 2 : 1, tw = kW * per;
    const int x0 = (std::max)(0, x - 14), y0 = (std::max)(0, y - 8), x1 = (std::min)(kW, x + 24), y1 = (std::min)(kH, y + 14);
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    for (int yy = y0; yy < y1; ++yy)
        for (int tx = x0 * per; tx < x1 * per; ++tx) {
            const std::size_t i = static_cast<std::size_t>(yy) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(tx);
            if (!(anyMask ? ((mask[i] & 0xFFFFFF) != 0 || comp[i] != cv.bg[i]) : comp[i] != cv.bg[i])) continue;
            minx = (std::min)(minx, tx);
            maxx = (std::max)(maxx, tx);
            miny = (std::min)(miny, yy);
            maxy = (std::max)(maxy, yy);
        }
    if (maxx < 0) return;
    out.w = maxx - minx + 1;
    out.h = maxy - miny + 1;
    if (out.w > 96 || out.h > 32) return;
    out.argb.assign(static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h), 0);
    out.onWall.assign(out.argb.size(), 0);
    for (int yy = miny; yy <= maxy; ++yy)
        for (int tx = minx; tx <= maxx; ++tx) {
            const std::size_t i = static_cast<std::size_t>(yy) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(tx);
            const std::size_t o = static_cast<std::size_t>(yy - miny) * static_cast<std::size_t>(out.w) + static_cast<std::size_t>(tx - minx);
            const bool own = anyMask && (mask[i] & 0xFFFFFF) != 0;   // a pixel of the actor's own image
            if (!own && comp[i] == cv.bg[i]) continue;
            out.argb[o] = comp[i];
            // not the actor's own and something of the background under it: the colour fringe the original's picture has on the walls and dots beside the sprite (the sprite's byte changes their
            // colour). It goes with the sprite only where the background has such a pixel under it at the place of the moment: otherwise it smeared across the empty maze while the sprite glided.
            if (!own && (cv.bg[i] & 0xFFFFFF) != 0) out.onWall[o] = 1;
        }
    out.relX = static_cast<float>(minx) / static_cast<float>(per) - static_cast<float>(x);
    out.relY = static_cast<float>(miny) - static_cast<float>(y);
    out.seq = s.seq;
    out.valid = true;
}

bool GameWindow::buildSmooth(std::int64_t nowNs) {
    const bool mono = colour_ == ColourMode::NativeMono;
    {   // the pictures the game has published since the last time
        std::lock_guard<std::mutex> lock(mutex_);
        if (useImage_) return false;
        for (const auto& s : shared_)
            if (s->seq > seenSeq_) local_.push_back(s);
        if (!shared_.empty()) seenSeq_ = shared_.back()->seq;
    }
    // the steps of the actors from the new pictures
    for (const auto& s : local_) {
        if (s->seq <= trackedSeq_) continue;
        trackedSeq_ = s->seq;
        if (!s->interp) {   // a rebuilt or sequence picture: nothing glides across it
            for (auto& t : tracks_) t.clear();
            for (auto& sp : sprites_) sp.valid = false;
            continue;
        }
        for (const FrameMove& m : s->moves)
            if (m.actor >= 0 && m.actor < kActorCount) tracks_[static_cast<std::size_t>(m.actor)].add(s->tNs, static_cast<float>(m.x), static_cast<float>(m.y), s->seq);
    }
    while (local_.size() > 4 && local_[1]->tNs < nowNs - 1'500'000'000) local_.pop_front();
    for (auto& t : tracks_) t.trim(nowNs - 1'500'000'000);
    if (local_.empty() || !local_.back()->interp) return false;   // (the newest picture was rebuilt or drawn by a sequence: show it as it is, at once)
    const std::int64_t delay0 = tracks_[0].delayNs();
    const std::int64_t sigma0 = nowNs - delay0;
    std::shared_ptr<const Snap> bgSnap = local_.front();
    for (const auto& s : local_)
        if (s->tNs <= sigma0) bgSnap = s;
    if (!bgSnap->interp) return false;
    // the background picture
    if (smoothBgSeq_ != bgSnap->seq || smoothBgMono_ != mono || smoothBg_.empty()) {
        if (mono) {
            monoPicture(bgSnap->bg, smoothBg_);
        } else {
            smoothBg_.assign(static_cast<std::size_t>(kW) * kH, 0);
            video::renderArgb(bgSnap->bg, smoothBg_);
        }
        smoothBgSeq_ = bgSnap->seq;
        smoothBgMono_ = mono;
    }
    // the sprites
    spriteDraws_.clear();
    std::uint64_t signature = bgSnap->seq * 1315423911ull;
    for (int a = 0; a < kActorCount; ++a) {
        const ActorTrack& tr = tracks_[static_cast<std::size_t>(a)];
        if (tr.empty()) continue;
        const ActorPlace pl = tr.at(nowNs - tr.delayNs());
        if (!pl.valid) continue;
        SpriteImg& sp = sprites_[static_cast<std::size_t>(a)];
        if (!sp.valid || sp.seq != pl.seq) {   // the step's picture is still in the history (it is at most a few steps old); else the sprite stays as it was
            for (const auto& s : local_)
                if (s->seq == pl.seq) {
                    // the place of the step: the last one of the actor in that picture
                    for (const FrameMove& m : s->moves)
                        if (m.actor == a) extractSprite(a, *s, m, mono);
                    break;
                }
            if (!sp.valid) continue;
        }
        D3dRenderer::SpriteDraw d;
        d.w = sp.w;
        d.h = sp.h;
        d.x = pl.x + sp.relX;
        d.y = pl.y + sp.relY;
        d.texelsPerPixel = mono ? 2 : 1;
        sp.drawArgb = sp.argb;
        {   // the recoloured pixels of the background only where the background has something now
            const int per = mono ? 2 : 1, bw = kW * per;
            const int X0 = static_cast<int>(std::lround(d.x * static_cast<float>(per))), Y0 = static_cast<int>(std::lround(d.y));
            for (std::size_t k = 0; k < sp.onWall.size(); ++k) {
                if (!sp.onWall[k]) continue;
                const int bx = X0 + static_cast<int>(k % static_cast<std::size_t>(sp.w)), by = Y0 + static_cast<int>(k / static_cast<std::size_t>(sp.w));
                const bool under = bx >= 0 && by >= 0 && bx < bw && by < kH && (smoothBg_[static_cast<std::size_t>(by) * static_cast<std::size_t>(bw) + static_cast<std::size_t>(bx)] & 0xFFFFFF) != 0;
                if (!under) sp.drawArgb[k] = 0;
            }
        }
        d.argb = sp.drawArgb.data();
        spriteDraws_.push_back(d);
        signature = signature * 1099511628211ull + static_cast<std::uint64_t>(std::lround(pl.x * 16.0f)) * 131 + static_cast<std::uint64_t>(std::lround(pl.y * 16.0f)) + static_cast<std::uint64_t>(a) * 7919ull;
    }
    if (signature != lastSignature_) {
        lastSignature_ = signature;
        ++distinct_;
    }
    return true;
}

bool GameWindow::renderFrame() {
    if (!d3d_ || !hwnd_) return false;
    std::array<std::uint32_t, kW * kH> pixels{};
    const std::int64_t now = nowNsQpc();
    const double dt = lastPaintNs_ == 0 ? 1e9 : std::min(1.0, static_cast<double>(now - lastPaintNs_) / 1e9);   // (real time between two pictures: the glow and the afterglow follow it)
    lastPaintNs_ = now;
    currentPixels(pixels.data(), dt);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    d3d_->resize(static_cast<int>(rc.right), static_cast<int>(rc.bottom));
    const Viewport vp = viewportFor(d3d_->width(), d3d_->height());
    // the modern FPS modes show the actors gliding between their steps (motion.h); Native shows the original's picture as it is. The afterglow (it works on whole pictures) and the pause menu
    // use the picture as it is.
    smoothActive_ = fps_ != FpsMode::Native && !menu_.open() && crt_.afterglow == 0 && buildSmooth(testClockNs_ != 0 ? testClockNs_ : now);
    if (smoothActive_) {
        const bool mono = colour_ == ColourMode::NativeMono;
        if (!d3d_->draw(mono ? pixels.data() : smoothBg_.data(), vp, backgroundFrame(d3d_->width(), d3d_->height(), vp), mono ? smoothBg_.data() : nullptr, &crtDraw_, &spriteDraws_)) return false;
    } else if (!d3d_->draw(pixels.data(), vp, backgroundFrame(d3d_->width(), d3d_->height(), vp), colour_ == ColourMode::NativeMono ? mono560_.data() : nullptr, &crtDraw_)) {
        return false;
    }
    if (smoothActive_) {
        ++smoothFrames_;
    } else if (paintedVersion_ != lastVersionCounted_) {   // the picture as it is: counted when its content differs from the one before (a tick that changes nothing is not a new picture)
        lastVersionCounted_ = paintedVersion_;
        std::uint64_t h = 1469598103934665603ull;
        for (std::uint32_t p : pixels) h = (h ^ p) * 1099511628211ull;
        if (h != lastPixelsHash_) {
            lastPixelsHash_ = h;
            ++distinct_;
        }
    }
    const std::int64_t drawn = nowNsQpc();
    if (!d3d_->present(fps_ == FpsMode::Unlocked)) return false;   // (Unlocked: not even the compositor's pace)
    const std::int64_t presented = nowNsQpc();
    drawSumMs_ += static_cast<double>(drawn - now) / 1e6;
    presentSumMs_ += static_cast<double>(presented - drawn) / 1e6;
    ++frames_;
    if (lastFrameNs_ != 0 && now - lastFrameNs_ < 250'000'000) {   // (a longer gap is a still picture: nothing new to show, not a slow frame)
        const double ms = static_cast<double>(now - lastFrameNs_) / 1e6;
        sumMs_ += ms;
        sumSqMs_ += ms * ms;
        maxMs_ = std::max(maxMs_, ms);
        ++intervals_;
    }
    lastFrameNs_ = now;
    return true;
}

void GameWindow::pacedFrame(bool everySlot) {   // a fixed rate shows a picture at every time of its grid (the same picture again when the game has nothing new); Unlocked shows a picture when there is a new one
    bool changed;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        changed = pageVersion_ != paintedVersion_ || afterglowBusy_;
    }
    if (!changed && !everySlot && !smoothActive_) return;
    if (d3d_) {
        renderFrame();
        ValidateRect(hwnd_, nullptr);
    } else {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void GameWindow::paint() {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd_, &ps);
    if (d3d_) {   // Direct3D 11: same picture, same whole-number scale, same bars
        renderFrame();
        EndPaint(hwnd_, &ps);
        return;
    }
    std::array<std::uint32_t, kW * kH> pixels{};
    const std::int64_t nowNs = static_cast<std::int64_t>(GetTickCount64()) * 1'000'000;
    const double dt = lastPaintNs_ == 0 ? 1e9 : std::min(1.0, static_cast<double>(nowNs - lastPaintNs_) / 1e9);
    lastPaintNs_ = nowNs;
    currentPixels(pixels.data(), dt);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const int s = effectiveScale();
    const int w = kW * s, h = kH * s;
    const Viewport gv = viewportFor(static_cast<int>(rc.right), static_cast<int>(rc.bottom));   // (the GDI drawing has no frames, only black bars)
    const int ox = gv.scale == s ? gv.x : std::max(0, (static_cast<int>(rc.right) - w) / 2), oy = gv.scale == s ? gv.y : std::max(0, (static_cast<int>(rc.bottom) - h) / 2);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = kW;
    bi.bmiHeader.biHeight = -kH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, ox, oy, w, h, 0, 0, kW, kH, pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    const BackgroundFill fill = backgroundFill(background_);
    HBRUSH black = CreateSolidBrush(RGB(static_cast<int>(fill.r * 255.0f + 0.5f), static_cast<int>(fill.g * 255.0f + 0.5f), static_cast<int>(fill.b * 255.0f + 0.5f)));
    const RECT bars[4] = {{0, 0, rc.right, oy}, {0, oy + h, rc.right, rc.bottom}, {0, oy, ox, oy + h}, {ox + w, oy, rc.right, oy + h}};
    for (const RECT& b : bars)
        if (b.right > b.left && b.bottom > b.top) FillRect(dc, &b, black);
    DeleteObject(black);
    EndPaint(hwnd_, &ps);
}

LRESULT GameWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_GETMINMAXINFO: {   // free resizing, but never smaller than a half-size picture
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        const RECT r = outerRect(0, 0, kMinClientW, kMinClientH);
        mm->ptMinTrackSize.x = r.right - r.left;
        mm->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_NCCALCSIZE:       // borderless windowed mode: the whole window is the picture area (a maximised window is cut to the work area, not to the overhanging frame)
        if (!borders_ && !fullscreen_ && wp) {
            if (IsZoomed(hwnd_)) {
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
                reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0] = mi.rcWork;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        if (!borders_ && !fullscreen_) {
            const LRESULT h = hitTest(lp);
            if (h == HTCAPTION && background_ == Background::Desktop) {   // the desktop's own window takes the mouse (moving and resizing it); the bare desktop moves the program's window
                RECT cr{};
                GetClientRect(hwnd_, &cr);
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(hwnd_, &pt);
                if (desktopHit(viewportFor(static_cast<int>(cr.right), static_cast<int>(cr.bottom)), pt.x, pt.y, menuOpen_.load()) != DeskHit::None) return HTCLIENT;
            }
            return (h == HTCAPTION && menuOpen_.load()) ? HTCLIENT : h;   // the picture moves the window, except while the menu needs the mouse
        }
        break;
    case WM_SETCURSOR:        // full screen without a menu: no mouse pointer over the picture
        if (LOWORD(lp) == HTCLIENT && fullscreen_ && !menuOpen_.load()) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (msg == WM_CAPTURECHANGED) {   // something took the mouse away: the drag ends where it is
            dragKind_ = DeskHit::None;
            return 0;
        }
        if (deskMouse(msg, wp, lp)) return 0;
        break;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_MOUSEWHEEL:
        if (msg != WM_MOUSEWHEEL && deskMouse(msg, wp, lp)) return 0;   // a drag or resize of the desktop window, or a click on its zoom box
        if (menu_.open()) {
            int px = -1, py = -1;
            if (msg == WM_MOUSEWHEEL) {
                menuAction(menu_.key(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? PauseMenu::Key::Up : PauseMenu::Key::Down));
            } else if (pictureCoords(lp, px, py)) {
                if (msg == WM_MOUSEMOVE) {
                    const int before = menu_.selected();
                    menu_.pointerMove(px, py);
                    if (menu_.selected() != before) menuChanged();
                } else {
                    menuAction(menu_.pointerClick(px, py));
                }
            }
            return 0;
        }
        break;
    case WM_DISPLAYCHANGE:   // resolution or monitor layout changed: a full-screen window must cover its monitor again
        if (fullscreen_) fitToMonitor();
        return 0;
    case WM_DPICHANGED:      // moved to a monitor with another scale setting: the window keeps its picture size in real pixels
        if (!fullscreen_) {
            const RECT* suggested = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            applyWindowedSize();
        }
        return 0;
    case WM_SIZE:
        if (d3d_ && wp != SIZE_MINIMIZED) d3d_->resize(static_cast<int>(LOWORD(lp)), static_cast<int>(HIWORD(lp)));
        rememberWindowRect();
        return 0;
    case WM_ENTERSIZEMOVE: inModalLoop_ = true; return 0;
    case WM_EXITSIZEMOVE: inModalLoop_ = false; return 0;
    case WM_MOVE:
        rememberWindowRect();
        return 0;
    case WM_TIMER:
        if (wp == kPadTimer) {
            pollPad();
            return 0;
        }
        if (wp == kRefreshTimer && (!paced_ || inModalLoop_)) {
            bool changed;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                changed = pageVersion_ != paintedVersion_ || afterglowBusy_;
            }
            if (changed || (book_ && book_->toastWaiting())) InvalidateRect(hwnd_, nullptr, FALSE);   // (a pop-up is timed by the clock, not by the game's pictures)
        }
        return 0;
    case WM_ACTIVATEAPP:   // another program came to the front (also when the window is minimised)
        if (wp == FALSE && settings_.pauseWhenLeft) pauseByItself();
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        inputDevice_ = 0;   // the keyboard is the device in use
        menu_.setInUseDevice(0);
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = msg == WM_SYSKEYDOWN || (lp & (1 << 29)) != 0;   // from the message itself (bit 29: Alt was down when the key was pressed), not from the keyboard now
        const bool repeat = (lp & (1 << 30)) != 0;   // key held down: the full screen switch must not flicker back and forth
        if (repeat && (wp == VK_F11 || (alt && wp == VK_RETURN))) return 0;
        if (handleHotkey(static_cast<unsigned>(wp), ctrl, alt)) return 0;
        if (!alt && !(repeat && wp == VK_ESCAPE) && menuKey(static_cast<unsigned>(wp))) return 0;   // a held Ctrl does not matter for the menu keys (Alt+Esc belongs to Windows)   // Esc and the menu keys never reach the game
        if (repeat && wp == VK_ESCAPE) return 0;
        if (menu_.open()) return 0;   // nothing else reaches the game while the menu is open
        if (const int dir = directionOf(settings_.keys, static_cast<unsigned>(wp)); dir >= 0) {   // a key the player gave to a direction (the arrows, unless changed): the original's keystroke
            pushKey(keystrokeOf(dir));
            swallowChar_ = true;   // (what the key would type is not for the game)
            return 0;
        }
        if (msg == WM_SYSKEYDOWN) break;  // Alt+F4 etc.: let Windows act
        return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        swallowChar_ = false;
        break;
    case WM_CHAR: {
        if (swallowChar_) { swallowChar_ = false; return 0; }
        unsigned c = static_cast<unsigned>(wp);
        if (c >= 0x80 || c == 0x1B || menu_.open()) return 0;   // Esc is the menu key now (the original pause is replaced); nothing reaches the game while the menu is open
        if (c >= 'a' && c <= 'z') c -= 0x20;  // the Apple II keyboard sends capitals
        pushKey(static_cast<std::uint8_t>(0x80 | c));
        return 0;
    }
    case WM_DESTROY:
        if (!logPath_.empty() && frames_.load() > 0) {   // what the paced loop did (for the real-program checks and reports)
            const FrameStats fs = frameStats();
            std::ofstream f{std::filesystem::path(logPath_), std::ios::app};
            f << "frames: fps=" << fpsModeKey(fps_) << " shown=" << fs.frames << " distinct=" << distinct_.load() << " smooth_frames=" << smoothFrames_ << " mean_ms=" << fs.meanMs << " max_ms=" << fs.maxMs << " deviation_ms=" << fs.deviationMs << " draw_ms=" << fs.drawMs << " present_ms=" << fs.presentMs << "\n";
        }
        KillTimer(hwnd_, kRefreshTimer);
        KillTimer(hwnd_, kPadTimer);
        saveSettings();   // the window's last place and size, the modes: written once more on the way out
        d3d_.reset();
        hwnd_ = nullptr;
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

LRESULT CALLBACK GameWindow::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GameWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<GameWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<GameWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle(msg, wp, lp);
}

int GameWindow::run() {
    // The paced message loop: pictures are shown on a fixed grid of times (the FPS setting), not when a window timer happens to fire (about every 15.6 ms). The next time is always the
    // previous one plus the period, so a late wake-up does not shift the grid; after a long stall the grid restarts instead of showing a burst of pictures.
    paced_ = true;
    PreciseTimer timer;
    std::int64_t next = nowNsQpc();
    int code = 0;
    for (;;) {
        MSG m;
        bool quit = false;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                code = static_cast<int>(m.wParam);
                quit = true;
                break;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (quit) break;
        const std::int64_t period = fpsPeriodNs(fps_);
        const std::int64_t now = nowNsQpc();
        if (period == 0 || now >= next) {
            pacedFrame(period != 0);
            if (period != 0) {
                next += period;
                if (now - next > 2 * period) next = now + period;   // far behind (the process was stopped): start the grid again
            }
        }
        if (period == 0 && smoothActive_) {   // Unlocked with the smooth motion: a picture as fast as the machine can make one (no waiting at all; the other threads get their turn)
            SwitchToThread();
            continue;
        }
        const std::int64_t wait = period == 0 ? 500'000 : std::max<std::int64_t>(0, next - nowNsQpc());
        if (timer.handle()) {
            LARGE_INTEGER due;
            due.QuadPart = -std::max<std::int64_t>(1, wait / 100);
            SetWaitableTimer(timer.handle(), &due, 0, nullptr, nullptr, FALSE);
            const HANDLE th = timer.handle();
            MsgWaitForMultipleObjectsEx(1, &th, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        } else {
            MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(std::max<std::int64_t>(1, wait / 1'000'000)), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
    paced_ = false;
    return code;
}

void GameWindow::close() {
    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

}  // namespace pacman::app
