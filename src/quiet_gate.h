#pragma once

#include <cstdint>

class QuietGate {
public:
    bool update(bool microphoneActive, bool enabled, std::uint64_t now, std::uint32_t stabilityMilliseconds) {
        if (!enabled) {
            quiet_ = false;
            stableAt_ = 0;
            return false;
        }
        if (microphoneActive) {
            quiet_ = true;
            stableAt_ = 0;
            return true;
        }
        if (!quiet_) return false;
        if (stabilityMilliseconds == 0) return reset();
        if (stableAt_ == 0) stableAt_ = now + stabilityMilliseconds;
        if (now < stableAt_) return true;
        return reset();
    }

    bool waiting() const { return quiet_ && stableAt_ != 0; }

private:
    bool reset() {
        quiet_ = false;
        stableAt_ = 0;
        return false;
    }

    bool quiet_ = false;
    std::uint64_t stableAt_ = 0;
};
