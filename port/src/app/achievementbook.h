// TASK-034-ACHIEVEMENTS: the player's progress in the achievement set (core/achievements.h): which are unlocked, kept in %LOCALAPPDATA%\PacmanAppleIIPort\achievements.ini (the environment variable
// PACMAN_ACHIEVEMENTS names another file), and the pop-ups that announce a new one. Thread-safe: the game thread unlocks, the window thread draws and the menu reads.
#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

#include "../core/achievements.h"
#include "../core/statistics.h"

namespace pacman::app {

class AchievementBook {
public:
    static constexpr std::int64_t kToastMs = 5000;   // how long a pop-up stays
    explicit AchievementBook(std::wstring path) : path_(std::move(path)) {}
    ~AchievementBook() { flushStats(); }   // (the totals of the last minutes are written when the program ends)
    static std::wstring defaultPath();
    const std::wstring& path() const noexcept { return path_; }
    void load();                                   // never fails: a missing or damaged file = nothing unlocked
    bool unlock(int index);                        // true when it is new (saved at once, a pop-up is queued)
    void reset();                                  // forgets all progress (saved)
    std::uint32_t mask() const;
    int count() const;
    int points() const;
    // The pop-up to show at `nowMs` (any steady clock in milliseconds): the index and how long it has been shown, or nothing. Pop-ups follow each other.
    std::optional<int> toast(std::int64_t nowMs, std::int64_t* ageMs = nullptr);
    bool toastWaiting() const;                     // a pop-up is on the screen or waiting for its turn (the window keeps repainting)
    static std::string format(std::uint32_t mask, const core::Statistics& stats = {});
    static std::uint32_t parse(const std::string& text);
    static core::Statistics parseStats(const std::string& text);   // all zero when the text has none (no file, a damaged file, an older file)
    // G9 statistics: kept in the same file, counted from the facts of every tick of a real game
    void statsNewGame();                           // a game starts
    void addTick(const core::TickFacts& f);        // saved now and then (a catch, a level, every half minute of play), and by flushStats
    core::Statistics stats() const;
    void flushStats();                             // saves the totals when they changed

private:
    bool save() const;
    std::wstring path_;
    mutable std::mutex m_;
    std::uint32_t mask_ = 0;
    core::Statistics stats_;
    std::int64_t gameCycles_ = 0, sinceSave_ = 0;
    bool statsDirty_ = false;
    std::deque<int> pending_;
    int current_ = -1;
    std::int64_t shownAt_ = 0;
};

}  // namespace pacman::app
