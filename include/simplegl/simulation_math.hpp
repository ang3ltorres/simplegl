#pragma once

#include <cmath>

// Gameplay math for lockstep peers built with the physics component.
// Angles are finite radians. Keep them bounded, as for Jolt itself.
namespace simplegl::sim {

struct SinCos { float sin, cos; };
[[nodiscard]] SinCos sincos(float angle) noexcept;
[[nodiscard]] inline float sin(float angle) noexcept { return sincos(angle).sin; }
[[nodiscard]] inline float cos(float angle) noexcept { return sincos(angle).cos; }
[[nodiscard]] float atan2(float y, float x) noexcept;
[[nodiscard]] float atan(float value) noexcept;
[[nodiscard]] float asin(float value) noexcept;

// Accumulate float products in double so large magnitudes don't
// overflow and small values don't disappear before the square root.
[[nodiscard]] inline float hypot(float x, float y, float z = 0) noexcept {
    return static_cast<float>(std::sqrt(double(x)*x + double(y)*y + double(z)*z));
}

} // namespace simplegl::sim
