#include <simplegl/simulation_math.hpp>

#include <Jolt/Jolt.h>
#include <Jolt/Math/Trigonometry.h>

namespace simplegl::sim {

SinCos sincos(float angle) noexcept {
    JPH::Vec4 s, c;
    JPH::Vec4::sReplicate(angle).SinCos(s, c);
    return {s.GetX(), c.GetX()};
}

float atan2(float y, float x) noexcept {
    // Jolt divides the smaller component by the larger. A stationary
    // direction has no denominator, so handle the axes explicitly.
    if (x == 0 && y == 0) return 0;
    return JPH::ATan2(y, x);
}

float atan(float value) noexcept { return JPH::ATan(value); }
float asin(float value) noexcept { return JPH::ASin(value); }

} // namespace simplegl::sim
