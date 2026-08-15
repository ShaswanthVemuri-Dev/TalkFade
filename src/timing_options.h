#pragma once

#include <array>

inline constexpr std::array<int, 10> kFadeOptions{
    100, 200, 300, 400, 500, 1000, 1500, 2000, 2500, 3000
};

constexpr int normalizedFadeDuration(int value) {
    int closest = kFadeOptions.front();
    int closestDistance = value > closest ? value - closest : closest - value;
    for (int option : kFadeOptions) {
        const int distance = value > option ? value - option : option - value;
        if (distance < closestDistance) {
            closest = option;
            closestDistance = distance;
        }
    }
    return closest;
}
