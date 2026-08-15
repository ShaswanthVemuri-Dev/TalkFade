#pragma once

constexpr float fadeCurve(float progress) {
    return progress * progress * progress * (progress * (progress * 6.0f - 15.0f) + 10.0f);
}
