#include <simplegl/math3d.hpp>
#include <simplegl/simulation_math.hpp>

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace simplegl {
namespace {
sim::SinCos rotation(float angle) {
#if defined(JPH_CROSS_PLATFORM_DETERMINISTIC)
    // Use identical transforms for simulation and rendering. Fall back to
    // full argument reduction for unusually large graphics-only angles.
    if (std::abs(angle) < 8192.f) return sim::sincos(angle);
#endif
    return {std::sin(angle), std::cos(angle)};
}
void finite(Vec3 value) {
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        throw std::invalid_argument("3D vectors must be finite");
    }
}
Vec3 normalized(Vec3 value) {
    const float length = sim::hypot(value.x, value.y, value.z);
    if (!std::isfinite(length) || length <= 1e-6f) throw std::invalid_argument("camera direction is degenerate");
    return value * (1.0f / length);
}
}

Mat4 operator*(const Mat4& left, const Mat4& right) noexcept {
    Mat4 result{{}};
    for (std::size_t column = 0; column < 4; ++column) {
        const auto offset = column * 4;
        for (std::size_t row = 0; row < 4; ++row) {
            result.values[offset + row] =
                left.values[row] * right.values[offset] +
                left.values[4 + row] * right.values[offset + 1] +
                left.values[8 + row] * right.values[offset + 2] +
                left.values[12 + row] * right.values[offset + 3];
        }
    }
    return result;
}

Mat4 translation(Vec3 offset) {
    finite(offset);
    Mat4 result;
    result.values[12] = offset.x;
    result.values[13] = offset.y;
    result.values[14] = offset.z;
    return result;
}

Mat4 scaling(Vec3 scale) {
    finite(scale);
    Mat4 result;
    result.values[0] = scale.x;
    result.values[5] = scale.y;
    result.values[10] = scale.z;
    return result;
}

Mat4 rotation_y(float radians) {
    if (!std::isfinite(radians)) throw std::invalid_argument("rotation must be finite");
    const auto [s, c] = rotation(radians);
    return {{c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1}};
}

Mat4 rotation_x(float radians) {
    if (!std::isfinite(radians)) throw std::invalid_argument("rotation must be finite");
    const auto [s, c] = rotation(radians);
    return {{1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1}};
}

Mat4 perspective(float fov, float aspect, float near_plane, float far_plane) {
    if (!std::isfinite(fov) || !std::isfinite(aspect) || !std::isfinite(near_plane) || !std::isfinite(far_plane) ||
        fov <= 0 || fov >= std::numbers::pi_v<float> || aspect <= 0 || near_plane <= 0 || far_plane <= near_plane) {
        throw std::invalid_argument("invalid perspective frustum");
    }
    const float cotangent = 1.0f / std::tan(fov / 2);
    const float depth = near_plane - far_plane;
    Mat4 result{{cotangent / aspect, 0, 0, 0, 0, cotangent, 0, 0,
                  0, 0, (far_plane + near_plane) / depth, -1,
                  0, 0, (2 * far_plane * near_plane) / depth, 0}};
    for (float value : result.values) {
        if (!std::isfinite(value)) throw std::invalid_argument("perspective matrix overflow");
    }
    return result;
}

Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up) {
    finite(eye); finite(target); finite(up);
    const Vec3 forward = normalized(target - eye);
    const Vec3 side = normalized(cross(forward, normalized(up)));
    const Vec3 vertical = cross(side, forward);
    Mat4 result{{side.x, vertical.x, -forward.x, 0, side.y, vertical.y, -forward.y, 0,
                  side.z, vertical.z, -forward.z, 0, -dot(side, eye), -dot(vertical, eye), dot(forward, eye), 1}};
    for (float value : result.values) {
        if (!std::isfinite(value)) throw std::invalid_argument("view matrix overflow");
    }
    return result;
}

} // namespace simplegl
