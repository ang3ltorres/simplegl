#pragma once

#include <simplegl/mesh3d.hpp>

namespace simplegl {

// Regular XZ grid of elevations relative to origin.y, in row-major order.
// Each quad splits from (x,z) to (x+1,z+1). Sampling, picking and the
// indexed collision mesh all use these exact triangles.
class HeightField {
public:
    HeightField(Vec3 origin, unsigned columns, unsigned rows, float spacing,
                std::vector<float> samples);

    // Outside the grid, return the height at the nearest edge.
    [[nodiscard]] float height(float x, float z) const noexcept;
    // First intersection on start + fraction * delta, including endpoints.
    // Unlike height(), this doesn't extend the terrain beyond its boundary.
    [[nodiscard]] std::optional<float> cast_ray(Vec3 start, Vec3 delta) const noexcept;
    [[nodiscard]] MeshData mesh() const;

private:
    Vec3 origin_;
    unsigned columns_, rows_;
    float spacing_, inverse_;
    std::vector<float> samples_;
};

} // namespace simplegl
