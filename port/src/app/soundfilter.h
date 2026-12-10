// S3: the Sound page's OUTPUT FILTER, the same three choices in all five Pac-Man ports. On the Apple II:
//   Off:  the square wave the machine sends to its speaker, as it is.
//   Soft: that wave through a gentle low-pass at 8 kHz (2nd-order Butterworth), which takes the hard edge off.
//   Warm: the small built-in speaker (core::renderSpeaker, TASK-033-S): the sound the program has always made, and the default.
// This file is pure (no operating-system calls).
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../core/squarewave.h"

namespace pacman::app {

enum class SoundFilter { Off = 0, Soft = 1, Warm = 2 };

inline core::Pcm renderSound(const std::vector<std::uint32_t>& clicks, std::int64_t totalCycles, int sampleRate, SoundFilter mode) {
    if (mode == SoundFilter::Warm) return core::renderSpeaker(clicks, totalCycles, sampleRate);
    core::Pcm out = core::renderClicks(clicks, totalCycles, sampleRate);
    if (mode == SoundFilter::Soft) {
        const double w = 2.0 * 3.14159265358979323846 * 8000.0 / sampleRate, cs = std::cos(w), alpha = std::sin(w) / (2.0 * 0.70710678), a0 = 1.0 + alpha;
        const double b0 = (1.0 - cs) / 2.0 / a0, b1 = (1.0 - cs) / a0, a1 = -2.0 * cs / a0, a2 = (1.0 - alpha) / a0;
        double z1 = 0, z2 = 0;
        for (std::int16_t& s : out.samples) {
            const double x = s, y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b0 * x - a2 * y;
            s = static_cast<std::int16_t>(std::floor((y > 32767.0 ? 32767.0 : y < -32768.0 ? -32768.0 : y) + 0.5));
        }
    }
    return out;
}

}  // namespace pacman::app
