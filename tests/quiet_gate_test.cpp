#include "fade_curve.h"
#include "quiet_gate.h"
#include "timing_options.h"

#include <cmath>
#include <cstdlib>

namespace {

void check(bool condition) {
    if (!condition) std::exit(1);
}

}

int main() {
    QuietGate gate;

    check(!gate.update(false, true, 0, 700));
    check(gate.update(true, true, 10, 700));
    check(gate.update(false, true, 20, 700));
    check(gate.waiting());
    check(gate.update(false, true, 719, 700));
    check(!gate.update(false, true, 720, 700));

    check(gate.update(true, true, 800, 700));
    check(!gate.update(false, false, 801, 700));
    check(!gate.waiting());

    check(gate.update(true, true, 900, 0));
    check(!gate.update(false, true, 901, 0));

    check(gate.update(true, true, 1000, 700));
    check(gate.update(false, true, 1100, 700));
    check(gate.waiting());
    check(gate.update(true, true, 1200, 700));
    check(!gate.waiting());
    check(gate.update(false, true, 1300, 700));
    check(gate.update(false, true, 1999, 700));
    check(!gate.update(false, true, 2000, 700));

    check(gate.update(true, true, 2100, 200));
    check(gate.update(false, true, 2110, 200));
    check(gate.update(false, true, 2309, 200));
    check(!gate.update(false, true, 2310, 200));

    check(fadeCurve(0.0f) == 0.0f);
    check(std::abs(fadeCurve(0.5f) - 0.5f) < 0.0001f);
    check(fadeCurve(1.0f) == 1.0f);

    check(kFadeOptions.front() == 100);
    check(kFadeOptions.back() == 3000);
    check(normalizedFadeDuration(50) == 100);
    check(normalizedFadeDuration(750) == 500);
    check(normalizedFadeDuration(2750) == 2500);
    for (std::size_t index = 1; index < kFadeOptions.size(); ++index) {
        check(kFadeOptions[index] > kFadeOptions[index - 1]);
    }

    float previous = 0.0f;
    for (int step = 1; step <= 100; ++step) {
        const float current = fadeCurve(static_cast<float>(step) / 100.0f);
        check(current >= previous);
        previous = current;
    }
}
