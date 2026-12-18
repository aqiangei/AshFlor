#pragma once
#include <algorithm>

namespace flix {
struct MapArrival {
    int previous = -1;
    double started = -1.0;
    double opacity(int realm, double now, bool playing) {
        if (!playing) {
            previous = -1;
            started = -1.0;
            return 0.0;
        }
        if (previous >= 0 && previous != realm) started = now;
        previous = realm;
        if (started < 0.0) return 0.0;
        const double t = std::clamp((now - started) / 0.20, 0.0, 1.0);
        return 0.36 * (1.0 - t) * (1.0 - t);
    }
};
} // namespace flix
