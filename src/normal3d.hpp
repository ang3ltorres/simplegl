#pragma once

#include <simplegl/math3d.hpp>

#include <algorithm>
#include <cmath>

namespace simplegl::detail {

inline bool finite(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline Vec3 unit_normal(Vec3 v) noexcept {
    const float scale = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
    if (!(scale > 0.0f) || !finite(v)) return {};
    v = {v.x / scale, v.y / scale, v.z / scale};
    return v * (1.0f / std::sqrt(dot(v, v)));
}

struct NormalTransform {
    std::array<float, 9> matrix{};
    bool mirrored{};
    bool valid{};

    [[nodiscard]] Vec3 apply(Vec3 n) const noexcept {
        return {
            matrix[0] * n.x + matrix[3] * n.y + matrix[6] * n.z,
            matrix[1] * n.x + matrix[4] * n.y + matrix[7] * n.z,
            matrix[2] * n.x + matrix[5] * n.y + matrix[8] * n.z
        };
    }
};

// The inverse transpose has cofactor columns divided by the determinant.
// Normalization cancels the magnitude of that division, so retain only its
// sign. A shared scale keeps the cofactor calculations in range.
inline NormalTransform normal_transform(Vec3 x, Vec3 y, Vec3 z) noexcept {
    const float scale = std::max({std::abs(x.x), std::abs(x.y), std::abs(x.z),
                                  std::abs(y.x), std::abs(y.y), std::abs(y.z),
                                  std::abs(z.x), std::abs(z.y), std::abs(z.z)});
    if (!(scale > 0.0f) || !finite(x) || !finite(y) || !finite(z)) return {};
    x = {x.x / scale, x.y / scale, x.z / scale};
    y = {y.x / scale, y.y / scale, y.z / scale};
    z = {z.x / scale, z.y / scale, z.z / scale};
    const Vec3 a = cross(y, z), b = cross(z, x), c = cross(x, y);
    const float determinant = dot(x, a);
    if (determinant == 0.0f) return {};
    const float sign = determinant < 0.0f ? -1.0f : 1.0f;
    return {{a.x * sign, a.y * sign, a.z * sign, b.x * sign, b.y * sign, b.z * sign,
             c.x * sign, c.y * sign, c.z * sign}, determinant < 0.0f, true};
}

} // namespace simplegl::detail
