// G7: the chime of an achievement: C6, E6, G6, C7, 80 ms each with a quick attack and a decay, the last one ringing on, 0.44 s in all (the same chime in all five ports).
// Mixed over the game's sound (AudioOutput::overlay), so the volume applies to it. Not a sound of the original.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pacman::app {

inline std::vector<std::int16_t> chimeSamples(int rate) {
    static constexpr double hz[4] = {1046.50, 1318.51, 1567.98, 2093.00};
    constexpr double pi = 3.14159265358979323846;
    const std::size_t note = static_cast<std::size_t>(rate * 0.08), length = 4 * note + static_cast<std::size_t>(rate * 0.12);
    const double attack = 0.004 * rate;
    std::vector<std::int16_t> out(length);
    for (std::size_t i = 0; i < length; ++i) {
        const std::size_t k = std::min<std::size_t>(i / note, 3);
        const double local = static_cast<double>(i - k * note);
        const double envelope = (local < attack ? local / attack : 1.0) * std::exp(-local / ((k == 3 ? 0.07 : 0.045) * rate));
        out[i] = static_cast<std::int16_t>(std::floor(0.22 * 32767.0 * envelope * std::sin(2.0 * pi * hz[k] * static_cast<double>(i) / rate) + 0.5));
    }
    return out;
}

}  // namespace pacman::app
