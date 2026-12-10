// G9 (parity project): the statistics page. Nine lifetime totals, the same in every port: games, play time, high score, wafers, power pills, ghosts eaten, deaths, most lives held and the longest game.
// This port also counts the ghosts eaten by colour (ghost 1 orange, 2 violet, 3 white, 4 green: the colours of the screen). Read-only: made from the facts of every tick of a real game (the demo counts for nothing).
// Play time is the game's own clock (the cycles the ticks cost), so a pause and the menus do not count. The totals are all zero when there is no saved file.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace pacman::core {

struct Statistics {
    std::uint32_t games = 0;            // games started
    std::int64_t playCycles = 0;        // the game's clock while playing
    std::uint32_t best = 0;             // the best score seen in play
    std::uint32_t wafers = 0;
    std::uint32_t pills = 0;            // power pills (energizers)
    std::uint32_t ghosts = 0;
    std::uint32_t ghostBy[4] = {0, 0, 0, 0};   // by colour: orange, violet, white, green
    std::uint32_t deaths = 0;
    std::uint32_t mostLives = 0;        // the most spare lives held at once (the life in play is not counted)
    std::int64_t longestCycles = 0;     // the longest game (one still going counts)
};

inline constexpr std::int64_t kStatCpuHz = 1'022'727;   // the Apple II's clock

// "12M 05S" below an hour, "3H 07M" from an hour on
inline std::string formatPlayTime(std::int64_t cycles) {
    const std::int64_t s = cycles / kStatCpuHz;
    char buf[32];
    if (s >= 3600) std::snprintf(buf, sizeof buf, "%lldH %02lldM", static_cast<long long>(s / 3600), static_cast<long long>(s / 60 % 60));
    else std::snprintf(buf, sizeof buf, "%lldM %02lldS", static_cast<long long>(s / 60), static_cast<long long>(s % 60));
    return buf;
}

}  // namespace pacman::core
