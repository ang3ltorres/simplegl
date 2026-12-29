#pragma once

#include <simplegl/math3d.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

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

class PhysicsWorld;

// Total height includes both rounded ends and must exceed twice the radius.
struct CharacterCapsule {
    float height = 1.80f;
    float radius = 0.30f;
    friend constexpr bool operator==(CharacterCapsule, CharacterCapsule) = default;
};

// Capture between ticks. Movement already queued by the application is
// separate from the current velocity (including platform motion and jumps).
struct CharacterMotion {
    Vec3 spawn, previous, position, velocity, pending;
    CharacterCapsule capsule;
    std::uint32_t groups{};
    bool jump{}, external{};
    // Support is the result of the previous step. Re-querying a crowded
    // platform after the last rider moved can change the first velocity.
    enum class Support : std::uint8_t { ground, slope, unsupported, air };
    Support support = Support::air;
    Vec3 support_velocity{};
    std::optional<std::size_t> platform{};
    bool on_body{};
    struct Contact {
        Vec3 normal, surface_normal;
        std::optional<std::size_t> obstacle;
    };
    std::vector<Contact> contacts{};
};

struct RigidMotion {
    Mat4 pose;
    Vec3 velocity, spin;
    bool active{};
};

// The pose is relative to the kinematic body's origin and has no scaling.
struct ColliderBox {
    Mat4 pose;
    Vec3 half_extent;
};

// Temporary rigid parts collide only with terrain. They cannot obstruct gameplay
// rays, characters or one another. Each parent must precede its children.
struct DebrisPart {
    Mat4 pose; // World-space center and orientation, no scaling.
    Vec3 half_extent;
    Vec3 velocity, spin; // World units/s and radians/s.
    float mass = 1;
    std::optional<std::size_t> parent{};
    Vec3 pivot{}; // World-space joint position.
    float swing = 0.8f;
    float twist = 0.35f;
    bool sleeping{};
    // Only captured joints need local frames. Ordinary effects can supply
    // a world-space pivot as before.
    struct JointFrame { Vec3 pivot, twist_axis, plane_axis; };
    std::optional<std::array<JointFrame,2>> frames{};
};

class Debris final {
    friend class PhysicsWorld;
public:
    Debris(PhysicsWorld& world, std::span<const DebrisPart> parts);
    ~Debris();
    Debris(const Debris&) = delete;
    Debris& operator=(const Debris&) = delete;
    // Last simulated center, independent of render interpolation.
    [[nodiscard]] Vec3 center(std::size_t part) const;
    // Current shapes, joints and velocities. The returned descriptions can
    // construct another Debris in the same pose, with no references to Jolt.
    void capture(std::span<DebrisPart> destination) const;
    // Add world-space motion (units/s, radians/s), waking sleeping pieces.
    void add_velocity(std::size_t part, Vec3 linear, Vec3 angular = {});
    [[nodiscard]] Mat4 transform(std::size_t part, float interpolation = 1) const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

// A rigid body suspended about its local origin by a six-axis spring.
// Uses Jolt inertia and impulses, but never collides or appears in scene rays.
// Apply the resulting local displacement to a mount, hull or other moving frame.
class SpringBody final {
public:
    SpringBody(PhysicsWorld& world, Vec3 half_extent, float mass, float frequency, float damping_ratio);
    ~SpringBody();
    SpringBody(const SpringBody&) = delete;
    SpringBody& operator=(const SpringBody&) = delete;
    // Impulse in N s, point relative to the resting center, in mount coordinates.
    void apply_impulse(Vec3 impulse, Vec3 point = {});
    [[nodiscard]] Mat4 transform(float interpolation = 1) const;
    [[nodiscard]] bool active() const;
    [[nodiscard]] RigidMotion capture() const;
    void restore(const RigidMotion& motion);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// A walking capsule registered in one world for its lifetime.
class Character final {
public:
    Character(PhysicsWorld& world, Vec3 spawn, CharacterCapsule capsule = {});
    ~Character();
    Character(const Character&) = delete;
    Character& operator=(const Character&) = delete;

    // Queue movement for the next world tick. Input is consumed once.
    void move(Vec3 velocity, bool jump_requested = false);
    // A kinematic obstacle can let selected groups pass. No groups by default.
    void set_collision_groups(std::uint32_t groups);
    // Keeps the feet fixed. Insufficient clearance leaves the old shape in place.
    [[nodiscard]] bool try_set_capsule(CharacterCapsule capsule);
    [[nodiscard]] CharacterCapsule capsule() const noexcept;
    void respawn(Vec3 feet);
    [[nodiscard]] Vec3 feet(float interpolation = 1.0f) const;
    [[nodiscard]] bool on_platform() const;
    // The kinematic box most directly opposing this motion in the last
    // contact update. The direction need not be normalized. No ray cast.
    [[nodiscard]] std::optional<std::size_t> blocking_box(Vec3 direction) const noexcept;
    // A network-driven character blocks others but skips local integration
    // until move() or respawn() returns control to the simulation.
    // An optional replacement capsule is applied without a local clearance test.
    void set_external_position(Vec3 feet, std::optional<CharacterCapsule> capsule = std::nullopt);
    [[nodiscard]] CharacterMotion capture() const;
    void restore(const CharacterMotion& motion);

private:
    friend class PhysicsWorld;
    struct State;
    std::unique_ptr<State> state_;
};

// A Y-up world with a static triangle mesh and independent walking capsules.
// The world owns its colliders and can outlive the source mesh and course.
class PhysicsWorld {
public:
    static constexpr unsigned ticks_per_second = 60;

    explicit PhysicsWorld(const MeshData& map);
    // Reserve extra rigid bodies for larger worlds and transient effects.
    PhysicsWorld(unsigned body_capacity, const MeshData& map);
    // Constructors with a spawn also provide the single-character convenience API.
    PhysicsWorld(const MeshData& map, Vec3 spawn);
    PhysicsWorld(const MeshData& map, const TrainingCourse& course, Vec3 spawn);
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Advance every local character and all rigid bodies once, at 60 Hz.
    void step();
    // Advances one tick using world-space walking velocity in units per second.
    void step(Vec3 walk_velocity);
    // A jump request is applied for this tick when the capsule is grounded.
    void step(Vec3 walk_velocity, bool jump_requested);
    // Move the character immediately and use these feet as its new spawn point.
    void respawn(Vec3 feet);
    // Use 0 for the previous pose, 1 for the current pose, or a fraction between them.
    [[nodiscard]] PhysicsPose pose(float interpolation) const;
    // Return the fraction along displacement of the closest collision, if any.
    // Optionally identify the kinematic box hit. Other hits and misses clear the index.
    // Exclude specified kinematic boxes, e.g. the parts of the firing vehicle.
    [[nodiscard]] std::optional<float> cast_ray(Vec3 start, Vec3 displacement,
        std::optional<std::size_t>* kinematic_index = nullptr,
        std::span<const std::size_t> excluded = {}) const;
    // Scripted obstacles block the character. Disable ray hits when the game
    // supplies a more precise intersection test for the same object.
    // A character passes through if any of its group bits are in pass_groups.
    [[nodiscard]] std::size_t add_kinematic_box(Vec3 center, Vec3 half_extent, bool ray_hits = true,
                                                 std::uint32_t pass_groups = 0);
    // Replace the local shape between ticks. All parts share the existing
    // handle, world pose, motion and ray filter. Supply at least one box.
    void set_kinematic_boxes(std::size_t index, std::span<const ColliderBox> parts);
    void set_kinematic_pose(std::size_t index, Vec3 center, float yaw);
    void set_kinematic_pose(std::size_t index, const Mat4& pose);
    [[nodiscard]] Mat4 kinematic_pose(std::size_t index) const;
    [[nodiscard]] std::size_t kinematic_count() const noexcept;
    // After reconstructing colliders, assign the saved public handles in one
    // batch. Removed bodies leave holes. No Jolt body IDs cross this boundary.
    void restore_kinematic_handles(std::span<const std::size_t> handles, std::size_t count);
    // Move over the next physics tick so riders inherit translation and rotation.
    void move_kinematic_box(std::size_t index, Vec3 center, float yaw);
    // Full rigid transform for moving platforms that pitch and roll.
    void move_kinematic_box(std::size_t index, const Mat4& pose);
    void remove_kinematic_box(std::size_t index);

    // The returned index identifies the box for the lifetime of this world.
    [[nodiscard]] std::size_t add_dynamic_box(Vec3 center, Vec3 half_extent, float mass);
    [[nodiscard]] Mat4 box_transform(std::size_t box, float interpolation) const;

private:
    friend class Character;
    friend class Debris;
    friend class SpringBody;
    PhysicsWorld(const MeshData& map, std::optional<Vec3> spawn, const TrainingCourse* course, unsigned capacity = 32);
    Character& primary() const;
    struct Impl;
    std::shared_ptr<Impl> impl_;
    std::unique_ptr<Character> primary_;
};

} // namespace simplegl
