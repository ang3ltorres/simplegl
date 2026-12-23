#include <simplegl/height_field.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace simplegl {
namespace {
bool finite(Vec3 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
}

HeightField::HeightField(Vec3 origin, unsigned columns, unsigned rows, float spacing,
                         std::vector<float> samples)
    : origin_(origin), columns_(columns), rows_(rows), spacing_(spacing),
      inverse_(spacing > 0 ? 1 / spacing : 0), samples_(std::move(samples)) {
    if (columns < 2 || rows < 2 || columns > std::numeric_limits<unsigned>::max() / rows ||
        samples_.size() != columns * rows || !(spacing > 0) || !std::isfinite(inverse_) ||
        !finite(origin) || !finite(origin + Vec3{spacing * float(columns - 1), 0, spacing * float(rows - 1)}) ||
        !std::ranges::all_of(samples_, [origin](float y) { return std::isfinite(origin.y + y); }))
        throw std::invalid_argument("Invalid height field dimensions or samples");
}

float HeightField::height(float x, float z) const noexcept {
    const auto u = std::clamp((x - origin_.x) * inverse_, 0.f, float(columns_ - 1));
    const auto v = std::clamp((z - origin_.z) * inverse_, 0.f, float(rows_ - 1));
    if (std::isnan(u) || std::isnan(v)) return std::numeric_limits<float>::quiet_NaN();
    const auto i = std::min(unsigned(u), columns_ - 2);
    const auto j = std::min(unsigned(v), rows_ - 2);
    const float a = u - float(i), b = v - float(j);
    const float* p = samples_.data() + j * columns_ + i;
    return origin_.y + (a >= b
        ? (1 - a) * p[0] + (a - b) * p[1] + b * p[columns_ + 1]
        : (1 - b) * p[0] + (b - a) * p[columns_] + a * p[columns_ + 1]);
}

std::optional<float> HeightField::cast_ray(Vec3 start, Vec3 delta) const noexcept {
    if (!finite(start) || !finite(delta)) return {};
    double enter = 0, exit = 1;
    const auto clip = [&](double x, double dx, double extent) {
        if (dx == 0) return x >= 0 && x <= extent;
        double a = -x / dx, b = (extent - x) / dx;
        if (a > b) std::swap(a, b);
        enter = std::max(enter, a);
        exit = std::min(exit, b);
        return enter <= exit;
    };
    const double x = (double(start.x) - origin_.x) / spacing_;
    const double z = (double(start.z) - origin_.z) / spacing_;
    const double dx = double(delta.x) / spacing_, dz = double(delta.z) / spacing_;
    if (!clip(x, dx, columns_ - 1) || !clip(z, dz, rows_ - 1)) return {};

    // The three families of triangle edges lie on integer x, z and x-z.
    // Between consecutive crossings both surface and ray are affine. This
    // also catches a grazing hit on a ridge between two clear endpoints.
    struct Axis {
        double next, stride;
        Axis(double coord, double speed, double begin)
            : next(std::numeric_limits<double>::infinity()), stride(next) {
            if (speed == 0) return;
            stride = 1 / std::abs(speed);
            const double at = coord + speed * begin;
            const double edge = speed > 0 ? std::floor(at) + 1 : std::ceil(at) - 1;
            next = (edge - coord) / speed;
        }
    };
    Axis a(x, dx, enter), b(z, dz, enter), c(x - z, dx - dz, enter);
    const auto gap = [&](double t) {
        const float px = float(start.x + t * delta.x), pz = float(start.z + t * delta.z);
        return start.y + t * delta.y - height(px, pz);
    };
    double d = gap(enter);
    if (d == 0) return float(enter);
    while (enter < exit) {
        const double t = std::min({a.next, b.next, c.next, exit});
        if (t > enter) {
            const double e = gap(t);
            if (e == 0 || (e < 0) != (d < 0))
                return float(enter + (t - enter) * d / (d - e));
            enter = t;
            d = e;
        }
        for (auto* axis : {&a, &b, &c}) {
            if (axis->next > t) continue;
            axis->next += axis->stride;
            if (axis->next <= t) return {}; // Degenerate scale beyond double precision.
        }
    }
    return {};
}

MeshData HeightField::mesh() const {
    MeshData out;
    out.vertices.reserve(samples_.size());
    out.indices.reserve(std::size_t(columns_ - 1) * (rows_ - 1) * 6);
    const auto [low, high] = std::ranges::minmax_element(samples_);
    out.bounds = {origin_ + Vec3{0, *low, 0},
                  origin_ + Vec3{float(columns_ - 1) * spacing_, *high, float(rows_ - 1) * spacing_}};
    for (unsigned j = 0; j < rows_; ++j) {
        for (unsigned i = 0; i < columns_; ++i) {
            const unsigned k = j * columns_ + i;
            out.vertices.push_back({origin_ + Vec3{float(i)*spacing_, samples_[k], float(j)*spacing_}});
            if (i+1 == columns_ || j+1 == rows_) continue;
            const unsigned n = k + columns_;
            out.indices.insert(out.indices.end(), {k,n,n+1, k,n+1,k+1});
        }
    }
    return out;
}

} // namespace simplegl
