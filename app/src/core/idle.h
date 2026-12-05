#pragma once
// When Wave lets the computer rest: nothing playing and nobody touching it for the minutes set in Settings.

#include <cmath>

namespace wave {

struct IdleRest {
    static constexpr double kWarn = 30;   // seconds of warning
    struct Now {
        bool stayAwake;     // keep the screen on, and Windows from sleeping by itself
        int warnSeconds;    // over 0: that long until it sleeps
        bool sleep;         // time to sleep (said once per idle spell)
    };

    void touched(double now) {   // a finger, the controller, a deck that moved
        since_ = now;
        due_ = false;
    }
    Now at(double now, double minutes) {
        if (minutes <= 0) return {true, 0, false};   // never
        const double left = since_ + minutes * 60 - now;
        if (left > 0) return {true, left <= kWarn ? int(std::ceil(left)) : 0, false};
        const bool first = !due_;
        due_ = true;
        return {false, 0, first};
    }

private:
    double since_ = 0;
    bool due_ = false;
};

}  // namespace wave
