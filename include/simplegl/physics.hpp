#pragma once

#include <simplegl/math3d.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>

namespace simplegl {

struct MeshData;

// Default ramp and lift layout, positioned relative to the map's floor height.
// Set the coordinates before passing the course to PhysicsWorld to use your own layout.
struct TrainingCourse {
    explicit TrainingCourse(float floor_y);

    std::array<Vec3, 6> ramp;
    Vec3 lift_bottom;       // Lift center at its lowest stop.
    Vec3 lift_half_extent;
};

struct PhysicsPose {
    Vec3 feet;
    Vec3 lift_center; // Zero in a world created without a training course.
};

// A Y-up world with a static triangle mesh and a walking capsule.
// The world owns its colliders and can outlive the source mesh and course.
class PhysicsWorld {
public:
    static constexpr unsigned ticks_per_second = 60;

    PhysicsWorld(const MeshData& map, Vec3 spawn);
    PhysicsWorld(const MeshData& map, const TrainingCourse& course, Vec3 spawn);
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Advances one tick using world-space walking velocity in units per second.
    void step(Vec3 walk_velocity);
    // A jump request is applied for this tick when the capsule is grounded.
    void step(Vec3 walk_velocity, bool jump_requested);
    // Move the character immediately and use these feet as its new spawn point.
    void respawn(Vec3 feet);
    // Use 0 for the previous pose, 1 for the current pose, or a fraction between them.
    [[nodiscard]] PhysicsPose pose(float interpolation) const;
    // Return the fraction along displacement of the closest collision, if any.
    [[nodiscard]] std::optional<float> cast_ray(Vec3 start, Vec3 displacement) const;
    // The returned index identifies the box for the lifetime of this world.
    [[nodiscard]] std::size_t add_dynamic_box(Vec3 center, Vec3 half_extent, float mass);
    [[nodiscard]] Mat4 box_transform(std::size_t box, float interpolation) const;

private:
    PhysicsWorld(const MeshData& map, Vec3 spawn, const TrainingCourse* course);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simplegl
