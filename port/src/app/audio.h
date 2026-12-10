// TASK-032-4 / 033-S: audio output through WASAPI shared mode, event driven (part of Windows; nothing to download). The first version used waveOut with small blocks; the device
// left gaps between the blocks (the 5 s jingle took 6.4 s), so the output is one continuous stream that a mixer thread fills. A sound is placed behind the nominal length of the
// sounds before it (so the original's spacing is kept) and the ring-out of the speaker (the part of a Pcm beyond `nominal`) is mixed over whatever follows instead of delaying it.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "../core/squarewave.h"

namespace pacman::app {

class AudioOutput {
public:
    ~AudioOutput() { close(); }
    bool open(int sampleRate = 44100);   // mono, 16 bit (the system converts); false if there is no audio device
    void close();
    bool ok() const noexcept { return running_.load(); }
    void play(const core::Pcm& pcm);     // starts behind the nominal length of what was played before; the ring-out overlaps; ignored if the device is not open
    void overlay(const std::vector<std::int16_t>& samples);   // mixed over what is playing from now on; takes no place in the order of the game's sounds (the achievement chime)
    bool busy();                         // the nominal length of something is still to be heard
    void pause();                        // silence; what is queued and where the sounds stand is kept exactly
    void resume();                       // continues from the very sample where it stopped (the device's last 20 ms are the only part that still plays out)
    void stop();                         // drop everything not yet handed to the device (mute)
    void setVolume(int tenths) noexcept { gain_ = tenths >= 10 ? 256 : tenths <= 0 ? 0 : 256 * tenths * tenths / 100; }   // squared: the steps sound about even

private:
    void run(int sampleRate);            // the mixer thread: sets up WASAPI, then keeps the device buffer full
    std::thread thread_;
    std::atomic<bool> running_{false};   // the device is open and the thread runs
    std::atomic<bool> quit_{false};
    std::atomic<bool> paused_{false};
    std::atomic<int> gain_{256};         // 256 = unchanged
    int rate_ = 0;
    std::mutex mutex_;
    std::vector<std::int32_t> pending_;  // mix of the samples not yet handed to the device; pending_[readPos_] is at position base_
    std::size_t readPos_ = 0;
    std::int64_t base_ = 0;              // samples handed to the device so far
    std::int64_t buffered_ = 0;          // samples handed over but not yet played (the device buffer's fill)
    std::int64_t scheduledEnd_ = 0;      // end of the nominal length of the last sound
    int result_ = 0;                     // 0 = still starting, 1 = open, -1 = failed (set by the thread under the lock)
};

}  // namespace pacman::app
