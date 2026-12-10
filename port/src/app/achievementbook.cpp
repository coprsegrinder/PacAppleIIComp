#include "achievementbook.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../core/achievements.h"

namespace pacman::app {

namespace {
void makeDirectories(const std::wstring& file) {
    for (std::size_t i = 0; i < file.size(); ++i)
        if (file[i] == L'\\' || file[i] == L'/') CreateDirectoryW(file.substr(0, i).c_str(), nullptr);   // an existing folder is fine
}
constexpr std::uint32_t kAll = (1u << core::kAchievementCount) - 1;
}  // namespace

std::wstring AchievementBook::defaultPath() {
    wchar_t env[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"PACMAN_ACHIEVEMENTS", env, MAX_PATH * 2) > 0) return env;
    wchar_t base[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH * 2) == 0) return L"pacman_achievements.ini";
    return std::wstring(base) + L"\\PacmanAppleIIPort\\achievements.ini";
}

std::string AchievementBook::format(std::uint32_t mask, const core::Statistics& st) {
    std::ostringstream o;
    o << "# Pac-Man (Apple II port): achievements unlocked. Written by the program.\n";
    o << "version=2\n";
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%06X", mask & kAll);
    o << "unlocked=" << buf << "\n";
    o << "stat_games=" << st.games << "\nstat_play_cycles=" << st.playCycles << "\nstat_best=" << st.best << "\nstat_wafers=" << st.wafers << "\nstat_pills=" << st.pills
      << "\nstat_ghosts=" << st.ghosts << "\nstat_ghost_orange=" << st.ghostBy[0] << "\nstat_ghost_violet=" << st.ghostBy[1] << "\nstat_ghost_white=" << st.ghostBy[2]
      << "\nstat_ghost_green=" << st.ghostBy[3] << "\nstat_deaths=" << st.deaths << "\nstat_most_lives=" << st.mostLives << "\nstat_longest_cycles=" << st.longestCycles << "\n";
    return o.str();
}

std::uint32_t AchievementBook::parse(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("unlocked=", 0) != 0) continue;
        const std::string v = line.substr(9);
        if (v.empty() || v.size() > 8) return 0;
        std::uint32_t mask = 0;
        for (char c : v) {
            int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else return 0;
            mask = (mask << 4) | static_cast<std::uint32_t>(d);
        }
        return mask & kAll;
    }
    return 0;
}

core::Statistics AchievementBook::parseStats(const std::string& text) {
    core::Statistics s;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t eq = line.find('=');
        if (line.rfind("stat_", 0) != 0 || eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), v = line.substr(eq + 1);
        if (v.empty() || v.size() > 18) continue;
        std::int64_t n = 0;
        bool ok = true;
        for (char c : v) {
            if (c < '0' || c > '9') ok = false;
            else n = n * 10 + (c - '0');
        }
        if (!ok) continue;   // a damaged number counts as 0
        const std::int64_t m = (std::min)(n, std::int64_t{0xFFFFFFFF});
        const auto u = static_cast<std::uint32_t>(m);
        if (key == "stat_games") s.games = u;
        else if (key == "stat_play_cycles") s.playCycles = n;
        else if (key == "stat_best") s.best = u;
        else if (key == "stat_wafers") s.wafers = u;
        else if (key == "stat_pills") s.pills = u;
        else if (key == "stat_ghosts") s.ghosts = u;
        else if (key == "stat_ghost_orange") s.ghostBy[0] = u;
        else if (key == "stat_ghost_violet") s.ghostBy[1] = u;
        else if (key == "stat_ghost_white") s.ghostBy[2] = u;
        else if (key == "stat_ghost_green") s.ghostBy[3] = u;
        else if (key == "stat_deaths") s.deaths = u;
        else if (key == "stat_most_lives") s.mostLives = u;
        else if (key == "stat_longest_cycles") s.longestCycles = n;
    }
    return s;
}

void AchievementBook::load() {
    std::ifstream f{std::filesystem::path(path_), std::ios::binary};
    std::uint32_t m = 0;
    core::Statistics st;   // no file, or one that cannot be read: all zero
    if (f) {
        std::ostringstream all;
        all << f.rdbuf();
        m = parse(all.str());
        st = parseStats(all.str());
    }
    std::lock_guard<std::mutex> lock(m_);
    mask_ = m;
    stats_ = st;
    statsDirty_ = false;
    sinceSave_ = 0;
}

bool AchievementBook::save() const {
    const std::wstring tmp = path_ + L".tmp";
    makeDirectories(path_);
    {
        std::ofstream f(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!f) return false;
        const std::string text = format(mask_, stats_);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        f.flush();
        if (!f) {
            f.close();
            DeleteFileW(tmp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool AchievementBook::unlock(int index) {
    if (index < 0 || index >= core::kAchievementCount) return false;
    std::lock_guard<std::mutex> lock(m_);
    const std::uint32_t bit = 1u << index;
    if (mask_ & bit) return false;
    mask_ |= bit;
    pending_.push_back(index);
    save();
    return true;
}

void AchievementBook::reset() {
    std::lock_guard<std::mutex> lock(m_);
    mask_ = 0;
    pending_.clear();
    current_ = -1;
    save();
}

std::uint32_t AchievementBook::mask() const {
    std::lock_guard<std::mutex> lock(m_);
    return mask_;
}

int AchievementBook::count() const {
    std::lock_guard<std::mutex> lock(m_);
    int n = 0;
    for (int i = 0; i < core::kAchievementCount; ++i) n += (mask_ >> i) & 1;
    return n;
}

int AchievementBook::points() const {
    std::lock_guard<std::mutex> lock(m_);
    int p = 0;
    for (int i = 0; i < core::kAchievementCount; ++i)
        if ((mask_ >> i) & 1) p += core::kAchievementDefs[static_cast<std::size_t>(i)].points;
    return p;
}

void AchievementBook::statsNewGame() {
    std::lock_guard<std::mutex> lock(m_);
    ++stats_.games;
    gameCycles_ = 0;
    statsDirty_ = true;
    save();
    statsDirty_ = false;
    sinceSave_ = 0;
}

void AchievementBook::addTick(const core::TickFacts& f) {
    std::lock_guard<std::mutex> lock(m_);
    stats_.playCycles += f.cycles;
    gameCycles_ += f.cycles;
    sinceSave_ += f.cycles;
    stats_.longestCycles = (std::max)(stats_.longestCycles, gameCycles_);
    stats_.best = (std::max)(stats_.best, f.score);
    stats_.mostLives = (std::max)(stats_.mostLives, static_cast<std::uint32_t>(f.spareLives));
    if (f.pellet) ++stats_.wafers;
    if (f.energizer) ++stats_.pills;
    for (int g = 0; g < 4; ++g)
        if (f.ghostEatenBy[g]) {
            ++stats_.ghosts;
            ++stats_.ghostBy[g];
        }
    if (f.caught) ++stats_.deaths;
    statsDirty_ = true;
    if (f.caught || f.levelComplete || sinceSave_ > 30 * core::kStatCpuHz) {
        save();
        statsDirty_ = false;
        sinceSave_ = 0;
    }
}

core::Statistics AchievementBook::stats() const {
    std::lock_guard<std::mutex> lock(m_);
    return stats_;
}

void AchievementBook::flushStats() {
    std::lock_guard<std::mutex> lock(m_);
    if (!statsDirty_) return;
    save();
    statsDirty_ = false;
    sinceSave_ = 0;
}

bool AchievementBook::toastWaiting() const {
    std::lock_guard<std::mutex> lock(m_);
    return current_ >= 0 || !pending_.empty();
}

std::optional<int> AchievementBook::toast(std::int64_t nowMs, std::int64_t* ageMs) {
    std::lock_guard<std::mutex> lock(m_);
    if (current_ >= 0 && nowMs - shownAt_ >= kToastMs) current_ = -1;
    if (current_ < 0 && !pending_.empty()) {
        current_ = pending_.front();
        pending_.pop_front();
        shownAt_ = nowMs;
    }
    if (current_ < 0) return std::nullopt;
    if (ageMs) *ageMs = nowMs - shownAt_;
    return current_;
}

}  // namespace pacman::app
