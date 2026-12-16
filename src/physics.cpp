#include <simplegl/physics.hpp>
#include <simplegl/mesh3d.hpp>
#include "normal3d.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace simplegl {
namespace {

constexpr JPH::ObjectLayer terrain_layer = 0;
constexpr JPH::ObjectLayer moving_layer = 1;
constexpr JPH::uint layer_count = 2;
constexpr float tick_seconds = 1.0f / PhysicsWorld::ticks_per_second;
constexpr float jump_speed = 4.5f;
constexpr unsigned lift_cycle_ticks = 14 * PhysicsWorld::ticks_per_second;
constexpr float lift_travel = 2.5f;

void validate_interpolation(float interpolation)
{
    if (!(interpolation >= 0 && interpolation <= 1)) {
        throw std::invalid_argument("pose interpolation must be between 0 and 1");
    }
}

JPH::Vec3 to_jolt(Vec3 point)
{
    return {point.x, point.y, point.z};
}

Vec3 from_jolt(JPH::RVec3Arg point)
{
    return {static_cast<float>(point.GetX()), static_cast<float>(point.GetY()), static_cast<float>(point.GetZ())};
}

class JoltRuntime
{
public:
    JoltRuntime()
    {
        JPH::RegisterDefaultAllocator();
        factory_ = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = factory_.get();
        JPH::RegisterTypes();
    }

    ~JoltRuntime()
    {
        JPH::UnregisterTypes();
        JPH::Factory::sInstance = nullptr;
    }

private:
    std::unique_ptr<JPH::Factory> factory_;
};

JPH::ShapeRefC checked_shape(const JPH::ShapeSettings::ShapeResult& result)
{
    if (result.HasError()) throw std::runtime_error(std::string("building collider: ") + result.GetError().c_str());
    return result.Get();
}

JPH::ShapeRefC map_shape(const MeshData& map)
{
    if (map.indices.empty() || map.indices.size() % 3 != 0) {
        throw std::invalid_argument("physics map needs triangle indices");
    }
    const auto position = [&map](std::uint32_t index) {
        if (index >= map.vertices.size() || !detail::finite(map.vertices[index].position)) {
            throw std::invalid_argument("physics map index must reference a finite position");
        }
        return to_jolt(map.vertices[index].position);
    };
    // The triangle-list constructor welds shared positions, including vertices
    // split at shading seams in the imported render mesh.
    JPH::TriangleList triangles;
    triangles.reserve(map.indices.size() / 3);
    for (std::size_t i = 0; i < map.indices.size(); i += 3)
    {
        const auto a = position(map.indices[i]);
        const auto b = position(map.indices[i + 1]);
        const auto c = position(map.indices[i + 2]);
        triangles.emplace_back(a, b, c);
    }
    JPH::MeshShapeSettings shape(triangles);
    return checked_shape(shape.Create());
}

JPH::ShapeRefC ramp_shape(const TrainingCourse& course)
{
    JPH::Array<JPH::Vec3> points;
    points.reserve(course.ramp.size());
    for (const auto point : course.ramp) points.push_back(to_jolt(point));
    JPH::ConvexHullShapeSettings shape(points, 0.0f);
    return checked_shape(shape.Create());
}
} // namespace

TrainingCourse::TrainingCourse(float floor_y) :
    ramp{{{1, floor_y, 12}, {4, floor_y, 12}, {1, floor_y, 15}, {4, floor_y, 15},
        {1, floor_y + 0.75f, 15}, {4, floor_y + 0.75f, 15}}},
    lift_bottom{2.5f, floor_y + 0.55f, 16.5f},
    lift_half_extent{1.5f, 0.20f, 1.5f}
{
}

struct PhysicsWorld::Impl
{
    struct BoxPose {
        JPH::RVec3 center;
        JPH::Quat rotation;
    };
    struct DynamicBox {
        JPH::BodyID body;
        BoxPose previous;
        BoxPose current;
    };

    JPH::BroadPhaseLayerInterfaceTable broad_layers{layer_count, layer_count};
    JPH::ObjectLayerPairFilterTable collision_pairs{layer_count};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> broad_filter;
    JPH::TempAllocatorImplWithMallocFallback scratch{256 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;
    JPH::Ref<JPH::CharacterVirtual> character;
    JPH::BodyID lift;
    JPH::CharacterVirtual::ExtendedUpdateSettings movement;
    Vec3 lift_bottom;
    Vec3 spawn;
    float respawn_y{};
    unsigned lift_tick{};
    PhysicsPose previous;
    PhysicsPose current;
    std::vector<DynamicBox> boxes;

    Impl(const MeshData& map, Vec3 feet, const TrainingCourse* course) :
        lift_bottom(course ? course->lift_bottom : Vec3{}), spawn(feet), previous{feet, lift_bottom}, current(previous)
    {
        broad_layers.MapObjectToBroadPhaseLayer(terrain_layer, JPH::BroadPhaseLayer(0));
        broad_layers.MapObjectToBroadPhaseLayer(moving_layer, JPH::BroadPhaseLayer(1));
        collision_pairs.EnableCollision(terrain_layer, moving_layer);
        collision_pairs.EnableCollision(moving_layer, moving_layer);
        broad_filter.emplace(broad_layers, layer_count, collision_pairs, layer_count);
        system.Init(32, 1, 64, 64, broad_layers, *broad_filter, collision_pairs);

        const auto terrain = map_shape(map);
        const float floor = course ? spawn.y : std::min(spawn.y, terrain->GetLocalBounds().mMin.GetY());
        respawn_y = floor - 5.0f;
        add_body(terrain, {}, JPH::EMotionType::Static, terrain_layer);
        if (course) {
            add_body(ramp_shape(*course), {}, JPH::EMotionType::Static, terrain_layer);
            const JPH::ShapeRefC lift_shape = new JPH::BoxShape(to_jolt(course->lift_half_extent), 0.0f);
            lift = add_body(lift_shape, lift_bottom, JPH::EMotionType::Kinematic, moving_layer);
        }
        system.OptimizeBroadPhase();

        constexpr float radius = 0.30f;
        constexpr float half_cylinder = 0.60f;
        JPH::CharacterVirtualSettings settings;
        settings.mShape = new JPH::CapsuleShape(half_cylinder, radius);
        // The character position tracks its feet. The capsule extends upward.
        settings.mShapeOffset = JPH::Vec3{0, half_cylinder + radius, 0};
        settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
        settings.mMaxSlopeAngle = std::numbers::pi_v<float> / 4.0f;
        settings.mEnhancedInternalEdgeRemoval = true;
        movement.mStickToFloorStepDown = JPH::Vec3(0, -0.22f, 0);
        movement.mWalkStairsStepUp = JPH::Vec3(0, 0.25f, 0);
        character = new JPH::CharacterVirtual(&settings, to_jolt(feet), JPH::Quat::sIdentity(), 0, &system);
        refresh_contacts();
    }

    JPH::BodyID add_body(const JPH::Shape* shape, Vec3 position, JPH::EMotionType motion,
        JPH::ObjectLayer layer)
    {
        JPH::BodyCreationSettings settings(shape, to_jolt(position), JPH::Quat::sIdentity(), motion, layer);
        const auto id = system.GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid()) throw std::runtime_error("could not add a physics body");
        return id;
    }

    void refresh_contacts()
    {
        character->RefreshContacts(system.GetDefaultBroadPhaseLayerFilter(moving_layer),
            system.GetDefaultLayerFilter(moving_layer), {}, {}, scratch);
    }

    void reset_character()
    {
        character->SetPosition(to_jolt(spawn));
        character->SetLinearVelocity(JPH::Vec3::sZero());
        refresh_contacts();
        current.feet = previous.feet = spawn;
    }

    void step(Vec3 walk_velocity, bool jump_requested)
    {
        previous = current;
        auto& bodies = system.GetBodyInterface();
        const bool has_lift = !lift.IsInvalid();
        if (has_lift) {
            lift_tick = (lift_tick + 1) % lift_cycle_ticks;
            const float time = static_cast<float>(lift_tick) * tick_seconds;
            // Wait at the bottom, ease up, wait at the top, then ease down.
            const float progress = std::clamp(std::min(time - 7.0f, 14.0f - time) / 2.5f, 0.0f, 1.0f);
            const float rise = lift_travel * progress * progress * (3.0f - 2.0f * progress);
            bodies.MoveKinematic(lift, to_jolt(lift_bottom + Vec3{0, rise, 0}), JPH::Quat::sIdentity(), tick_seconds);
        }

        // Use the contact point's velocity so the rider follows the lift.
        character->UpdateGroundVelocity();
        const auto ground_velocity = character->GetGroundVelocity();
        const float vertical_speed = character->GetLinearVelocity().GetY();
        const bool grounded = character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround &&
            vertical_speed - ground_velocity.GetY() < 0.1f;
        auto inherited = grounded ? ground_velocity : JPH::Vec3(0, vertical_speed, 0);
        if (jump_requested && grounded) inherited += JPH::Vec3(0, jump_speed, 0);
        const auto gravity = system.GetGravity();
        character->SetLinearVelocity(to_jolt(walk_velocity) + inherited + gravity * tick_seconds);
        character->ExtendedUpdate(tick_seconds, gravity, movement,
            system.GetDefaultBroadPhaseLayerFilter(moving_layer), system.GetDefaultLayerFilter(moving_layer),
            {}, {}, scratch);
        // CharacterVirtual advances in ExtendedUpdate. A static map has no
        // rigid bodies to integrate until a lift or a dynamic box is present.
        if ((has_lift || !boxes.empty()) &&
            system.Update(tick_seconds, 1, &scratch, &jobs) != JPH::EPhysicsUpdateError::None)
        {
            throw std::runtime_error("physics step exceeded its contact or body-pair limits");
        }

        current.feet = from_jolt(character->GetPosition());
        if (has_lift) current.lift_center = from_jolt(bodies.GetPosition(lift));
        for (auto& box : boxes) {
            box.previous = box.current;
            bodies.GetPositionAndRotation(box.body, box.current.center, box.current.rotation);
        }
        if (current.feet.y < respawn_y)
        {
            reset_character();
        }
    }
};

PhysicsWorld::PhysicsWorld(const MeshData& map, Vec3 spawn) : PhysicsWorld(map, spawn, nullptr)
{
}

PhysicsWorld::PhysicsWorld(const MeshData& map, const TrainingCourse& course, Vec3 spawn) :
    PhysicsWorld(map, spawn, &course)
{
}

PhysicsWorld::PhysicsWorld(const MeshData& map, Vec3 spawn, const TrainingCourse* course)
{
    if (!detail::finite(spawn)) throw std::invalid_argument("physics spawn must be finite");
    if (course && (!std::ranges::all_of(course->ramp, detail::finite) ||
        !detail::finite(course->lift_bottom) || !detail::finite(course->lift_half_extent) ||
        course->lift_half_extent.x <= 0 || course->lift_half_extent.y <= 0 || course->lift_half_extent.z <= 0)) {
        throw std::invalid_argument("physics course needs finite coordinates and positive lift dimensions");
    }
    static const JoltRuntime runtime;
    impl_ = std::make_unique<Impl>(map, spawn, course);
}

PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::step(Vec3 walk_velocity)
{
    step(walk_velocity, false);
}

void PhysicsWorld::step(Vec3 walk_velocity, bool jump_requested)
{
    if (!detail::finite(walk_velocity)) throw std::invalid_argument("walk velocity must be finite");
    impl_->step(walk_velocity, jump_requested);
}

void PhysicsWorld::respawn(Vec3 feet)
{
    if (!detail::finite(feet)) throw std::invalid_argument("physics spawn must be finite");
    impl_->spawn = feet;
    impl_->reset_character();
}

PhysicsPose PhysicsWorld::pose(float interpolation) const
{
    validate_interpolation(interpolation);
    const auto& [previous_feet, previous_lift] = impl_->previous;
    const auto& [feet, lift] = impl_->current;
    return {previous_feet + (feet - previous_feet) * interpolation,
        previous_lift + (lift - previous_lift) * interpolation};
}

std::optional<float> PhysicsWorld::cast_ray(Vec3 start, Vec3 displacement) const
{
    if (!detail::finite(start) || !detail::finite(displacement) || displacement == Vec3{}) {
        throw std::invalid_argument("ray needs a finite origin and nonzero displacement");
    }
    const JPH::RRayCast ray{JPH::RVec3(start.x, start.y, start.z), to_jolt(displacement)};
    JPH::RayCastResult hit;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, hit)) return std::nullopt;
    return hit.mFraction;
}

std::size_t PhysicsWorld::add_dynamic_box(Vec3 center, Vec3 half_extent, float mass)
{
    if (!detail::finite(center) || !detail::finite(half_extent) ||
        half_extent.x <= 0 || half_extent.y <= 0 || half_extent.z <= 0 ||
        !std::isfinite(mass) || mass <= 0) {
        throw std::invalid_argument("dynamic box needs finite coordinates, positive dimensions, and positive mass");
    }
    const float convex_radius = std::min(0.02f, std::min({half_extent.x, half_extent.y, half_extent.z}) * 0.5f);
    const JPH::ShapeRefC shape = new JPH::BoxShape(to_jolt(half_extent), convex_radius);
    const Impl::BoxPose pose{to_jolt(center), JPH::Quat::sIdentity()};
    JPH::BodyCreationSettings settings(shape, pose.center, pose.rotation, JPH::EMotionType::Dynamic, moving_layer);
    settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
    settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    settings.mMassPropertiesOverride.mMass = mass;

    // Allocate tracking storage before registering the body with Jolt.
    auto& box = impl_->boxes.emplace_back(Impl::DynamicBox{{}, pose, pose});
    box.body = impl_->system.GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::Activate);
    if (box.body.IsInvalid()) {
        impl_->boxes.pop_back();
        throw std::runtime_error("could not add a dynamic box");
    }
    return impl_->boxes.size() - 1;
}

Mat4 PhysicsWorld::box_transform(std::size_t index, float interpolation) const
{
    validate_interpolation(interpolation);
    const auto& box = impl_->boxes.at(index);
    const auto center = from_jolt(box.previous.center + (box.current.center - box.previous.center) * interpolation);
    const auto rotation = box.previous.rotation.SLERP(box.current.rotation, interpolation);
    const auto x = rotation.RotateAxisX();
    const auto y = rotation.RotateAxisY();
    const auto z = rotation.RotateAxisZ();
    return {{x.GetX(), x.GetY(), x.GetZ(), 0, y.GetX(), y.GetY(), y.GetZ(), 0,
        z.GetX(), z.GetY(), z.GetZ(), 0, center.x, center.y, center.z, 1}};
}

} // namespace simplegl
