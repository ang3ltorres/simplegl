#pragma once

#include <array>

namespace simplegl {

struct Vec3 {
    float x{};
    float y{};
    float z{};
    friend constexpr bool operator==(Vec3, Vec3) = default;
};

constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator*(Vec3 a, float scale) { return {a.x * scale, a.y * scale, a.z * scale}; }
constexpr float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Column-major matrices; column vectors; right-handed world with Y up.
// Angles are radians. GLES clip-space depth is [-1, 1].
struct Mat4 {
    std::array<float, 16> values{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

[[nodiscard]] Mat4 operator*(const Mat4& left, const Mat4& right) noexcept;
[[nodiscard]] Mat4 translation(Vec3 offset);
[[nodiscard]] Mat4 scaling(Vec3 scale);
[[nodiscard]] Mat4 rotation_y(float radians);
[[nodiscard]] Mat4 rotation_x(float radians);
[[nodiscard]] Mat4 perspective(float vertical_fov, float aspect, float near_plane, float far_plane);
[[nodiscard]] Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up = {0, 1, 0});

} // namespace simplegl
