#include <simplegl/physics.hpp>
#include <simplegl/mesh3d.hpp>
#include "normal3d.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Geometry/AABox4.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace simplegl {
namespace {

constexpr JPH::ObjectLayer terrain_layer = 0;
constexpr JPH::ObjectLayer moving_layer = 1;
constexpr JPH::ObjectLayer no_ray_layer = 2;
constexpr JPH::ObjectLayer debris_layer = 3;
constexpr JPH::ObjectLayer spring_layer = 4;
constexpr JPH::uint layer_count = 5;

struct RayExclusions final : JPH::BodyFilter {
    const std::vector<JPH::BodyID>& boxes;
    std::span<const std::size_t> excluded;

    RayExclusions(const std::vector<JPH::BodyID>& ids, std::span<const std::size_t> indices)
        : boxes(ids), excluded(indices) {}

    bool ShouldCollide(const JPH::BodyID& id) const override {
        for (const auto index : excluded)
            if (index < boxes.size() && id == boxes[index]) return false;
        return true;
    }
};

struct RayLayers final : JPH::ObjectLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer == terrain_layer || layer == moving_layer; }
};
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

// A rider can inherit motion from a character who already moved later in
// the original tick. A fresh query alone would lose that support result.
class WalkingController final : public JPH::CharacterVirtual {
public:
    using JPH::CharacterVirtual::CharacterVirtual;

    void restore_support(const CharacterMotion& motion, const std::vector<JPH::BodyID>& bodies)
    {
        mGroundState = EGroundState(motion.support);
        mGroundVelocity = to_jolt(motion.support_velocity);
        if (motion.platform) mGroundBodyID = bodies.at(*motion.platform);
        else if (!motion.on_body) mGroundBodyID = JPH::BodyID{};

        // ExtendedUpdate first cancels motion into the preceding tick's
        // steep contacts. Supply those exact planes, including an empty
        // list. Jolt 5.7's recorder is internal here. It never reads file
        // bytes, pointer values or body IDs from the application.
        if (motion.contacts.empty() && (mGroundState==EGroundState::OnGround ||
                                        mGroundState==EGroundState::InAir)) return;
        JPH::StateRecorderImpl state;
        CharacterBase::SaveState(state);
        state.Write(GetPosition());
        state.Write(GetRotation());
        state.Write(GetLinearVelocity());
        state.Write(tick_seconds);
        state.Write(false);
        state.Write(JPH::uint32(motion.contacts.size()));
        for (const auto& plane : motion.contacts) {
            if (!detail::finite(plane.normal) || !detail::finite(plane.surface_normal))
                throw std::invalid_argument("nonfinite contact plane");
            JPH::CharacterContact c{};
            c.mPosition = GetPosition();
            c.mLinearVelocity = JPH::Vec3::sZero();
            c.mContactNormal = to_jolt(plane.normal);
            c.mSurfaceNormal = to_jolt(plane.surface_normal);
            c.mHadCollision = true;
            if (plane.obstacle) c.mBodyB = bodies.at(*plane.obstacle);
            c.SaveState(state);
        }
        state.Rewind();
        RestoreState(state);
        if (state.IsFailed()) throw std::runtime_error("could not restore character contacts");
    }
};

struct Character::State final : JPH::BodyFilter {
    std::uint32_t groups{};
    bool ShouldCollideLocked(const JPH::Body& body) const override {
        return (groups & body.GetUserData()) == 0;
    }
    std::shared_ptr<PhysicsWorld::Impl> world;
    JPH::Ref<WalkingController> controller;
    CharacterCapsule capsule;
    bool resize(CharacterCapsule dimensions, float tolerance);
    Vec3 spawn, previous, current;
    Vec3 velocity{};
    bool jump{};
    bool external{};
    std::size_t slot{};
};

struct PhysicsWorld::Impl
{
    struct BoxPose {
        JPH::RVec3 center;
        JPH::Quat rotation;
    };
    static BoxPose rigid_pose(const Mat4& pose);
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
    std::unique_ptr<JPH::JobSystemThreadPool> workers;
    JPH::PhysicsSystem system;

    // Publishing jobs costs more than the solve on small islands. Only wake
    // workers for bursts of active debris and keep character motion serial.
    JPH::JobSystem* step_jobs() {
        if (effects.empty() || system.GetNumActiveBodies(JPH::EBodyType::RigidBody) < 192) return &jobs;
        if (!workers) {
            static const unsigned cores = std::thread::hardware_concurrency();
            if (cores < 3) return &jobs;
            const int count = int(std::min(3u, cores - 2));
            workers = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, count);
        }
        return workers.get();
    }

    // Shape bounds are invariant between character moves. Check them in a
    // contiguous array before asking Jolt for the actual contact manifolds.
    // Sequential updates preserve registration order and see earlier moves.
    struct CharacterPairs final : JPH::CharacterVsCharacterCollision {
        // Four candidates per SIMD test. Only dereference controllers for
        // actual overlaps and visit them in the original registration order.
        struct Bounds {
            JPH::Vec4 minimum[3], maximum[3];
            Bounds() {
                for (unsigned lane = 0; lane < 4; ++lane) set(lane, JPH::AABox{});
            }
            unsigned overlaps(const JPH::AABox& box) const {
                return unsigned(JPH::AABox4VsBox(box, minimum[0], minimum[1], minimum[2],
                                                maximum[0], maximum[1], maximum[2]).GetTrues());
            }
            void set(unsigned lane, const JPH::AABox& box) {
                for (unsigned axis = 0; axis < 3; ++axis) {
                    minimum[axis][lane] = box.mMin[axis];
                    maximum[axis][lane] = box.mMax[axis];
                }
            }
        };
        std::vector<Character::State*> entries;
        std::vector<Bounds> groups;
        mutable JPH::CharacterVsCharacterCollisionSimple nearby;

        void refresh(Character::State& actor) {
            const auto& c = *actor.controller;
            auto box = c.GetShape()->GetWorldSpaceBounds(c.GetCenterOfMassTransform().ToMat44(), JPH::Vec3::sOne());
            // Leave tolerance for the difference between world coordinates
            // and Jolt's relative coordinates in the narrow phase.
            box.ExpandBy(JPH::Vec3::sReplicate(c.GetCharacterPadding()+0.001f));
            groups[actor.slot/4].set(unsigned(actor.slot%4), box);
        }

        void add(Character::State& actor) {
            actor.slot = entries.size();
            if (actor.slot/4 == groups.size()) groups.emplace_back();
            entries.push_back(&actor);
            refresh(actor);
        }

        void remove(const Character::State& actor) {
            entries.erase(entries.begin()+static_cast<std::ptrdiff_t>(actor.slot));
            for (auto i = actor.slot; i < entries.size(); ++i) {
                entries[i]->slot = i;
                // Compact in the same order without querying every shape.
                auto& to = groups[i/4];
                const auto& from = groups[(i+1)/4];
                for (unsigned axis = 0; axis < 3; ++axis) {
                    to.minimum[axis][unsigned(i%4)] = from.minimum[axis][unsigned((i+1)%4)];
                    to.maximum[axis][unsigned(i%4)] = from.maximum[axis][unsigned((i+1)%4)];
                }
            }
            if (entries.size()%4 == 0) groups.pop_back();
            else groups.back().set(unsigned(entries.size()%4), JPH::AABox{});
        }

        // ExtendedUpdate also queries at proposed poses, e.g. a step up a
        // stair. Use its transform and the entire sweep, including padding.
        bool filter(const JPH::CharacterVirtual* c, JPH::RMat44Arg pose,
                    float padding, JPH::Vec3Arg sweep) const {
            auto bounds = c->GetShape()->GetWorldSpaceBounds(pose.ToMat44(), JPH::Vec3::sOne());
            bounds.ExpandBy(JPH::Vec3::sReplicate(padding));
            bounds.mMin += JPH::Vec3::sMin(sweep, JPH::Vec3::sZero());
            bounds.mMax += JPH::Vec3::sMax(sweep, JPH::Vec3::sZero());
            nearby.mCharacters.clear();
            std::size_t base = 0;
            for (const auto& group : groups) {
                unsigned mask = group.overlaps(bounds);
                while (mask) {
                    const auto i = base + unsigned(std::countr_zero(mask));
                    if (i >= entries.size()) break;
                    const auto& other = entries[i]->controller;
                    if (other.GetPtr() != c) nearby.Add(other);
                    mask &= mask - 1;
                }
                base += 4;
            }
            return !nearby.mCharacters.empty();
        }

        void CollideCharacter(const JPH::CharacterVirtual* c, JPH::RMat44Arg pose,
            const JPH::CollideShapeSettings& settings, JPH::RVec3Arg offset,
            JPH::CollideShapeCollector& out) const override {
            if (filter(c, pose, settings.mMaxSeparationDistance, JPH::Vec3::sZero()))
                nearby.CollideCharacter(c, pose, settings, offset, out);
            else out.SetUserData(0);
        }

        void CastCharacter(const JPH::CharacterVirtual* c, JPH::RMat44Arg pose, JPH::Vec3Arg sweep,
            const JPH::ShapeCastSettings& settings, JPH::RVec3Arg offset,
            JPH::CastShapeCollector& out) const override {
            // Jolt's movement validator may extend the cast beyond fraction
            // one by the moving character's padding, even for a zero extra radius.
            if (filter(c, pose, settings.mExtraConvexRadius + c->GetCharacterPadding(), sweep))
                nearby.CastCharacter(c, pose, sweep, settings, offset, out);
            else out.SetUserData(0);
        }
    } collisions;
    // A bounded cache shares common sizes without retaining every intermediate
    // height used by a continuously resizing character. Jolt retains active shapes.
    struct CachedCapsule {
        CharacterCapsule dimensions;
        JPH::ShapeRefC shape;
    };
    std::array<CachedCapsule, 8> capsules{};
    std::size_t next_capsule{};
    JPH::BodyID lift;
    JPH::CharacterVirtual::ExtendedUpdateSettings movement;
    Vec3 lift_bottom;
    float respawn_y{};
    unsigned lift_tick{};
    Vec3 previous_lift, current_lift;
    std::vector<DynamicBox> boxes;
    std::vector<DynamicBox*> springs;
    std::vector<Debris::State*> effects;
    void update_effects();
    std::vector<JPH::BodyID> kinematic;
    std::vector<JPH::BodyID> moving_platforms;

    // Jolt reuses slots. Public handles stay stable even while shots are in
    // flight, so verify the full ID (including its sequence) on a reverse lookup.
    struct PlatformSlot {
        std::size_t handle{};
        bool moving{};
    };
    std::vector<PlatformSlot> slots;

    std::optional<std::size_t> box_handle(JPH::BodyID id) const noexcept
    {
        const auto index = slots[id.GetIndex()].handle;
        if (index < kinematic.size() && kinematic[index] == id) return index;
        return std::nullopt;
    }

    void queue_platform(JPH::BodyID id)
    {
        auto& slot = slots[id.GetIndex()];
        if (!slot.moving) {
            moving_platforms.push_back(id);
            slot.moving = true;
        }
    }

    bool cancel_platform(JPH::BodyID id)
    {
        auto& slot = slots[id.GetIndex()];
        if (!slot.moving) return false;
        std::erase(moving_platforms, id);
        slot.moving = false;
        return true;
    }

    Impl(const MeshData& map, Vec3 feet, const TrainingCourse* course, unsigned capacity) :
        lift_bottom(course ? course->lift_bottom : Vec3{}), previous_lift(lift_bottom), current_lift(lift_bottom), slots(capacity)
    {
        broad_layers.MapObjectToBroadPhaseLayer(terrain_layer, JPH::BroadPhaseLayer(0));
        broad_layers.MapObjectToBroadPhaseLayer(moving_layer, JPH::BroadPhaseLayer(1));
        broad_layers.MapObjectToBroadPhaseLayer(no_ray_layer, JPH::BroadPhaseLayer(1));
        broad_layers.MapObjectToBroadPhaseLayer(debris_layer, JPH::BroadPhaseLayer(2));
        broad_layers.MapObjectToBroadPhaseLayer(spring_layer, JPH::BroadPhaseLayer(3));
        collision_pairs.EnableCollision(debris_layer, terrain_layer);
        collision_pairs.EnableCollision(no_ray_layer, moving_layer);
        collision_pairs.EnableCollision(terrain_layer, moving_layer);
        collision_pairs.EnableCollision(moving_layer, moving_layer);
        broad_filter.emplace(broad_layers, layer_count, collision_pairs, layer_count);
        system.Init(capacity, 1, 2*capacity, 2*capacity, broad_layers, *broad_filter, collision_pairs);

        const auto terrain = map_shape(map);
        const float floor = course ? feet.y : std::min(feet.y, terrain->GetLocalBounds().mMin.GetY());
        respawn_y = floor - 5.0f;
        add_body(terrain, {}, JPH::EMotionType::Static, terrain_layer);
        if (course) {
            add_body(ramp_shape(*course), {}, JPH::EMotionType::Static, terrain_layer);
            const JPH::ShapeRefC lift_shape = new JPH::BoxShape(to_jolt(course->lift_half_extent), 0.0f);
            lift = add_body(lift_shape, lift_bottom, JPH::EMotionType::Kinematic, moving_layer);
        }
        system.OptimizeBroadPhase();

        movement.mStickToFloorStepDown = JPH::Vec3(0, -0.22f, 0);
        movement.mWalkStairsStepUp = JPH::Vec3(0, 0.25f, 0);
    }

    const JPH::Shape* capsule_shape(CharacterCapsule dimensions)
    {
        for (const auto& entry : capsules) {
            if (entry.shape && entry.dimensions == dimensions) return entry.shape;
        }
        const auto [height, radius] = dimensions;
        const float center = height * 0.5f;
        if (!std::isfinite(height) || !std::isfinite(radius) || radius <= 0 || center <= radius)
            throw std::invalid_argument("capsule needs a positive radius and height greater than its diameter");

        // Translate the capsule so every size has its origin at the feet.
        const JPH::ShapeRefC shape = new JPH::CapsuleShape(center - radius, radius);
        auto& entry = capsules[next_capsule];
        entry.shape = new JPH::RotatedTranslatedShape(JPH::Vec3(0, center, 0), JPH::Quat::sIdentity(), shape);
        entry.dimensions = dimensions;
        next_capsule = (next_capsule + 1) % capsules.size();
        return entry.shape;
    }

    JPH::BodyID add_body(const JPH::Shape* shape, Vec3 position, JPH::EMotionType motion,
        JPH::ObjectLayer layer, std::uint32_t pass_groups = 0)
    {
        JPH::BodyCreationSettings settings(shape, to_jolt(position), JPH::Quat::sIdentity(), motion, layer);
        settings.mUserData = pass_groups;
        const auto id = system.GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid()) throw std::runtime_error("could not add a physics body");
        return id;
    }

    void refresh_contacts(Character::State& actor)
    {
        actor.controller->RefreshContacts(system.GetDefaultBroadPhaseLayerFilter(moving_layer),
            system.GetDefaultLayerFilter(moving_layer), actor, {}, scratch);
    }

    void reset_character(Character::State& actor)
    {
        actor.controller->SetPosition(to_jolt(actor.spawn));
        actor.controller->SetLinearVelocity(JPH::Vec3::sZero());
        refresh_contacts(actor);
        actor.current = actor.previous = actor.spawn;
        actor.velocity = {};
        actor.jump = actor.external = false;
        collisions.refresh(actor);
    }

    void advance(Character::State& actor)
    {
        if (actor.external) return;
        auto* character = actor.controller.GetPtr();
        actor.previous = actor.current;
        // Use ground velocity at the rider's position, including platform rotation.
        character->UpdateGroundVelocity();
        const auto ground_velocity = character->GetGroundVelocity();
        const float vertical_speed = character->GetLinearVelocity().GetY();
        const bool grounded = character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround &&
            vertical_speed - ground_velocity.GetY() < 0.1f;
        auto inherited = grounded ? ground_velocity : JPH::Vec3(0, vertical_speed, 0);
        if (actor.jump && grounded) inherited += JPH::Vec3(0, jump_speed, 0);
        const auto gravity = system.GetGravity();
        character->SetLinearVelocity(to_jolt(actor.velocity) + inherited + gravity * tick_seconds);
        character->ExtendedUpdate(tick_seconds, gravity, movement,
            system.GetDefaultBroadPhaseLayerFilter(moving_layer), system.GetDefaultLayerFilter(moving_layer),
            actor, {}, scratch);
        actor.velocity = {};
        actor.jump = false;
        actor.current = from_jolt(character->GetPosition());
        if (actor.current.y < respawn_y) reset_character(actor);
        else collisions.refresh(actor);
    }

    void step()
    {
        previous_lift = current_lift;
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

        for (auto* actor : collisions.entries) advance(*actor);
        // Advance platforms once after all characters have sampled their velocities.
        if ((has_lift || !effects.empty() || !springs.empty() || !boxes.empty() || !moving_platforms.empty()) &&
            system.Update(tick_seconds, 1, &scratch, step_jobs()) != JPH::EPhysicsUpdateError::None)
        {
            throw std::runtime_error("physics step exceeded its contact or body-pair limits");
        }

        // MoveKinematic sets persistent velocities. Each request lasts just one tick.
        for (auto id : moving_platforms) {
            slots[id.GetIndex()].moving = false;
            bodies.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        }
        moving_platforms.clear();

        if (!effects.empty()) update_effects();
        for (auto* box : springs) {
            box->previous = box->current;
            bodies.GetPositionAndRotation(box->body, box->current.center, box->current.rotation);
        }
        if (has_lift) current_lift = from_jolt(bodies.GetPosition(lift));
        for (auto& box : boxes) {
            box.previous = box.current;
            bodies.GetPositionAndRotation(box.body, box.current.center, box.current.rotation);
        }
    }
};

Character::Character(PhysicsWorld& world, Vec3 spawn, CharacterCapsule capsule) : state_(std::make_unique<State>())
{
    if (!detail::finite(spawn)) throw std::invalid_argument("physics spawn must be finite");
    auto& scene = *world.impl_;
    state_->world = world.impl_;
    state_->spawn = state_->current = state_->previous = spawn;

    // Each settings instance assigns a unique Jolt character ID. Only the shape is shared.
    JPH::CharacterVirtualSettings settings;
    state_->capsule = capsule;
    settings.mShape = scene.capsule_shape(capsule);
    settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -capsule.radius);
    settings.mMaxSlopeAngle = std::numbers::pi_v<float> / 4.0f;
    settings.mEnhancedInternalEdgeRemoval = true;
    state_->controller = new WalkingController(&settings, to_jolt(spawn), JPH::Quat::sIdentity(), 0, &scene.system);
    state_->controller->SetCharacterVsCharacterCollision(&scene.collisions);
    scene.refresh_contacts(*state_);
    scene.collisions.add(*state_);
}

Character::~Character()
{
    auto& scene = *state_->world;
    scene.collisions.remove(*state_);
}

void Character::move(Vec3 velocity, bool jump_requested)
{
    if (!detail::finite(velocity)) throw std::invalid_argument("walk velocity must be finite");
    if (state_->external) state_->world->refresh_contacts(*state_);
    state_->external = false;
    state_->velocity = velocity;
    state_->jump = jump_requested;
}

void Character::set_collision_groups(std::uint32_t groups)
{
    if (groups == state_->groups) return;
    state_->groups = groups;
    if (!state_->external) state_->world->refresh_contacts(*state_);
}

bool Character::State::resize(CharacterCapsule dimensions, float tolerance)
{
    if (capsule == dimensions) return true;
    auto& system = world->system;
    const auto* shape = world->capsule_shape(dimensions);
    if (!controller->SetShape(shape, tolerance, system.GetDefaultBroadPhaseLayerFilter(moving_layer),
                              system.GetDefaultLayerFilter(moving_layer), *this, {}, world->scratch)) return false;
    controller->SetSupportingVolume(JPH::Plane(JPH::Vec3::sAxisY(), -dimensions.radius));
    capsule = dimensions;
    world->collisions.refresh(*this);
    return true;
}

bool Character::try_set_capsule(CharacterCapsule capsule)
{
    return state_->resize(capsule, 0.03f);
}

CharacterCapsule Character::capsule() const noexcept
{
    return state_->capsule;
}

void Character::respawn(Vec3 feet)
{
    if (!detail::finite(feet)) throw std::invalid_argument("physics spawn must be finite");
    state_->spawn = feet;
    state_->world->reset_character(*state_);
}

Vec3 Character::feet(float interpolation) const
{
    validate_interpolation(interpolation);
    return state_->previous + (state_->current - state_->previous) * interpolation;
}

bool Character::on_platform() const
{
    if (state_->external) return false;
    const auto id = state_->controller->GetGroundBodyID();
    if (id.IsInvalid() || !state_->controller->IsSupported()) return false;
    const auto& scene = *state_->world;
    return id == scene.lift || scene.box_handle(id).has_value();
}

std::optional<std::size_t> Character::blocking_box(Vec3 direction) const noexcept
{
    if (state_->external) return std::nullopt;
    const auto movement = to_jolt(direction);
    std::optional<std::size_t> result;
    float opposition = 0;
    for (const auto& contact : state_->controller->GetActiveContacts()) {
        // Predictive contacts and sensors have not blocked the capsule.
        if (!contact.mHadCollision || contact.mWasDiscarded || contact.mBodyB.IsInvalid()) continue;
        const float strength = -contact.mContactNormal.Dot(movement);
        if (strength <= opposition) continue;
        if (const auto handle = state_->world->box_handle(contact.mBodyB)) {
            result = handle;
            opposition = strength;
        }
    }
    return result;
}

void Character::set_external_position(Vec3 feet, std::optional<CharacterCapsule> capsule)
{
    if (!detail::finite(feet)) throw std::invalid_argument("character position must be finite");
    if (capsule) state_->resize(*capsule, std::numeric_limits<float>::max());
    state_->external = true;
    state_->previous = state_->current = feet;
    state_->controller->SetPosition(to_jolt(feet));
    state_->controller->SetLinearVelocity(JPH::Vec3::sZero());
    state_->world->collisions.refresh(*state_);
}

CharacterMotion Character::capture() const
{
    const auto& actor = *state_;
    const auto& c = *actor.controller;
    const auto body = c.GetGroundBodyID();
    CharacterMotion motion{actor.spawn, actor.previous, actor.current, from_jolt(c.GetLinearVelocity()),
            actor.velocity, actor.capsule, actor.groups, actor.jump, actor.external,
            CharacterMotion::Support(c.GetGroundState()), from_jolt(c.GetGroundVelocity()),
            body.IsInvalid() ? std::nullopt : actor.world->box_handle(body), !body.IsInvalid()};
    if (!actor.external) {
        const bool steep = motion.support == CharacterMotion::Support::unsupported ||
                           motion.support == CharacterMotion::Support::slope;
        for (const auto& p : c.GetActiveContacts()) {
            if (!p.mHadCollision || p.mWasDiscarded) continue;
            const auto handle = p.mBodyB.IsInvalid() ? std::nullopt : actor.world->box_handle(p.mBodyB);
            if (handle || steep)
                motion.contacts.push_back({from_jolt(p.mContactNormal),from_jolt(p.mSurfaceNormal),handle});
        }
    }
    return motion;
}

void Character::restore(const CharacterMotion& motion)
{
    if (!detail::finite(motion.spawn) || !detail::finite(motion.previous) ||
        !detail::finite(motion.velocity) || !detail::finite(motion.pending) ||
        !detail::finite(motion.support_velocity) || motion.support > CharacterMotion::Support::air)
        throw std::invalid_argument("nonfinite character motion");
    set_external_position(motion.position, motion.capsule);
    auto& actor = *state_;
    actor.spawn = motion.spawn;
    actor.previous = motion.previous;
    actor.velocity = motion.pending;
    actor.jump = motion.jump;
    actor.groups = motion.groups;
    actor.external = motion.external;
    actor.controller->SetLinearVelocity(to_jolt(motion.velocity));
    if (!actor.external) {
        actor.world->refresh_contacts(actor);
        actor.controller->restore_support(motion,actor.world->kinematic);
    }
}

PhysicsWorld::PhysicsWorld(const MeshData& map) : PhysicsWorld(map, std::nullopt, nullptr)
{
}

PhysicsWorld::PhysicsWorld(const MeshData& map, Vec3 spawn) : PhysicsWorld(map, spawn, nullptr)
{
}

PhysicsWorld::PhysicsWorld(const MeshData& map, const TrainingCourse& course, Vec3 spawn) :
    PhysicsWorld(map, spawn, &course)
{
}

PhysicsWorld::PhysicsWorld(unsigned capacity, const MeshData& map) :
    PhysicsWorld(map, std::nullopt, nullptr, capacity)
{
}

PhysicsWorld::PhysicsWorld(const MeshData& map, std::optional<Vec3> spawn, const TrainingCourse* course, unsigned capacity)
{
    if (capacity == 0 || capacity > JPH::BodyID::cMaxBodyIndex)
        throw std::invalid_argument("invalid physics body capacity");
    if (spawn && !detail::finite(*spawn)) throw std::invalid_argument("physics spawn must be finite");
    if (course && (!std::ranges::all_of(course->ramp, detail::finite) ||
        !detail::finite(course->lift_bottom) || !detail::finite(course->lift_half_extent) ||
        course->lift_half_extent.x <= 0 || course->lift_half_extent.y <= 0 || course->lift_half_extent.z <= 0)) {
        throw std::invalid_argument("physics course needs finite coordinates and positive lift dimensions");
    }
    static const JoltRuntime runtime;
    impl_ = std::make_shared<Impl>(map, spawn.value_or(Vec3{}), course, capacity);
    if (spawn) primary_ = std::make_unique<Character>(*this, *spawn);
}

PhysicsWorld::~PhysicsWorld() = default;

Character& PhysicsWorld::primary() const
{
    if (!primary_) throw std::logic_error("single-character API requires a world constructed with a spawn");
    return *primary_;
}

void PhysicsWorld::step()
{
    impl_->step();
}

void PhysicsWorld::step(Vec3 walk_velocity)
{
    step(walk_velocity, false);
}

void PhysicsWorld::step(Vec3 walk_velocity, bool jump_requested)
{
    primary().move(walk_velocity, jump_requested);
    step();
}

void PhysicsWorld::respawn(Vec3 feet)
{
    primary().respawn(feet);
}

PhysicsPose PhysicsWorld::pose(float interpolation) const
{
    return {primary().feet(interpolation),
        impl_->previous_lift + (impl_->current_lift - impl_->previous_lift) * interpolation};
}

std::optional<float> PhysicsWorld::cast_ray(Vec3 start, Vec3 displacement,
                                            std::optional<std::size_t>* kinematic_index,
                                            std::span<const std::size_t> excluded) const
{
    if (kinematic_index) kinematic_index->reset();
    if (!detail::finite(start) || !detail::finite(displacement) || displacement == Vec3{}) {
        throw std::invalid_argument("ray needs a finite origin and nonzero displacement");
    }
    const JPH::RRayCast ray{JPH::RVec3(start.x, start.y, start.z), to_jolt(displacement)};
    JPH::RayCastResult hit;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, RayLayers{},
            RayExclusions(impl_->kinematic, excluded))) return std::nullopt;
    if (kinematic_index) *kinematic_index = impl_->box_handle(hit.mBodyID);
    return hit.mFraction;
}

std::size_t PhysicsWorld::add_kinematic_box(Vec3 center, Vec3 half_extent, bool ray_hits, std::uint32_t pass_groups)
{
    if (!detail::finite(center) || !detail::finite(half_extent) ||
        half_extent.x <= 0 || half_extent.y <= 0 || half_extent.z <= 0) {
        throw std::invalid_argument("invalid kinematic box");
    }
    const JPH::ShapeRefC shape = new JPH::BoxShape(to_jolt(half_extent), 0.0f);
    auto& ids = impl_->kinematic;
    ids.emplace_back();
    try {
        ids.back() = impl_->add_body(shape, center, JPH::EMotionType::Kinematic,
                                     ray_hits ? moving_layer : no_ray_layer, pass_groups);
    } catch (...) {
        ids.pop_back();
        throw;
    }
    impl_->slots[ids.back().GetIndex()] = {ids.size() - 1};
    return ids.size() - 1;
}

void PhysicsWorld::set_kinematic_pose(std::size_t index, Vec3 center, float yaw)
{
    const auto id = impl_->kinematic.at(index);
    if (id.IsInvalid() || !detail::finite(center) || !std::isfinite(yaw)) {
        throw std::invalid_argument("invalid kinematic pose or removed body");
    }
    if (impl_->cancel_platform(id)) {
        impl_->system.GetBodyInterface().SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    }
    const auto rotation = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), yaw);
    impl_->system.GetBodyInterface().SetPositionAndRotationWhenChanged(
        id, to_jolt(center), rotation, JPH::EActivation::DontActivate);
}

void PhysicsWorld::set_kinematic_pose(std::size_t index, const Mat4& pose)
{
    const auto id = impl_->kinematic.at(index);
    if (id.IsInvalid()) throw std::invalid_argument("removed kinematic body");
    const auto [center,rotation] = Impl::rigid_pose(pose);
    auto& bodies = impl_->system.GetBodyInterface();
    if (impl_->cancel_platform(id))
        bodies.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    bodies.SetPositionAndRotationWhenChanged(id,center,rotation,JPH::EActivation::DontActivate);
}

std::size_t PhysicsWorld::kinematic_count() const noexcept
{
    return impl_->kinematic.size();
}

void PhysicsWorld::restore_kinematic_handles(std::span<const std::size_t> handles, std::size_t count)
{
    if (handles.size() != impl_->kinematic.size() || !impl_->moving_platforms.empty())
        throw std::invalid_argument("expected one handle per collider between ticks");
    std::vector<JPH::BodyID> restored(count);
    for (std::size_t i = 0; i < handles.size(); ++i) {
        const auto body = impl_->kinematic[i];
        if (body.IsInvalid()) continue;
        const auto handle = handles[i];
        if (handle >= count || !restored[handle].IsInvalid())
            throw std::invalid_argument("invalid or duplicate collider handle");
        restored[handle] = body;
    }
    // Validate the complete table before changing any reverse lookup.
    for (std::size_t i = 0; i < count; ++i)
        if (!restored[i].IsInvalid()) impl_->slots[restored[i].GetIndex()].handle = i;
    impl_->kinematic.swap(restored);
}

void PhysicsWorld::move_kinematic_box(std::size_t index, Vec3 center, float yaw)
{
    const auto id = impl_->kinematic.at(index);
    if (id.IsInvalid() || !detail::finite(center) || !std::isfinite(yaw)) {
        throw std::invalid_argument("invalid kinematic pose or removed body");
    }
    impl_->queue_platform(id);
    impl_->system.GetBodyInterface().MoveKinematic(id, to_jolt(center),
        JPH::Quat::sRotation(JPH::Vec3::sAxisY(), yaw), tick_seconds);
}

PhysicsWorld::Impl::BoxPose PhysicsWorld::Impl::rigid_pose(const Mat4& pose)
{
    const auto& m = pose.values;
    const Vec3 center{m[12],m[13],m[14]};
    const Vec3 x{m[0],m[1],m[2]}, y{m[4],m[5],m[6]}, z{m[8],m[9],m[10]};
    if (m[3]!=0 || m[7]!=0 || m[11]!=0 || m[15]!=1 ||
        !detail::finite(center) || !detail::finite(x) || !detail::finite(y) ||
        !detail::finite(z) || std::abs(dot(x,x)-1)>.001f || std::abs(dot(y,y)-1)>.001f ||
        std::abs(dot(z,z)-1)>.001f || std::abs(dot(x,y))>.001f || std::abs(dot(y,z))>.001f ||
        std::abs(dot(x,z))>.001f || dot(cross(x,y),z)<.999f)
        throw std::invalid_argument("expected a rigid kinematic pose");
    auto basis = JPH::Mat44::sIdentity();
    basis.SetAxisX(to_jolt(x));
    basis.SetAxisY(to_jolt(y));
    basis.SetAxisZ(to_jolt(z));
    return {to_jolt(center),basis.GetQuaternion().Normalized()};
}

void PhysicsWorld::set_kinematic_boxes(std::size_t index, std::span<const ColliderBox> parts)
{
    const auto id = impl_->kinematic.at(index);
    if (id.IsInvalid() || parts.empty())
        throw std::invalid_argument("expected a live body and at least one box");
    JPH::StaticCompoundShapeSettings boxes;
    boxes.mSubShapes.reserve(parts.size());
    for (const auto& part : parts) {
        const auto half = part.half_extent;
        if (!detail::finite(half) || std::min({half.x,half.y,half.z})<=0)
            throw std::invalid_argument("invalid collider half extent");
        const auto [center,rotation] = Impl::rigid_pose(part.pose);
        boxes.AddShape(JPH::Vec3(center),rotation,new JPH::BoxShape(to_jolt(half),0.0f));
    }
    // Build before exchanging so a bad input leaves the previous shape intact.
    const auto shape = checked_shape(boxes.Create(impl_->scratch));
    impl_->system.GetBodyInterface().SetShape(id,shape,true,JPH::EActivation::DontActivate);
}

void PhysicsWorld::move_kinematic_box(std::size_t index, const Mat4& pose)
{
    const auto id = impl_->kinematic.at(index);
    if (id.IsInvalid()) throw std::invalid_argument("removed kinematic body");
    const auto [center,rotation] = Impl::rigid_pose(pose);
    impl_->queue_platform(id);
    impl_->system.GetBodyInterface().MoveKinematic(id,center,rotation,tick_seconds);
}

void PhysicsWorld::remove_kinematic_box(std::size_t index)
{
    auto& id = impl_->kinematic.at(index);
    if (id.IsInvalid()) return;
    auto& bodies = impl_->system.GetBodyInterface();
    impl_->cancel_platform(id);
    bodies.RemoveBody(id);
    bodies.DestroyBody(id);
    id = JPH::BodyID{};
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

struct Debris::State {
    std::shared_ptr<PhysicsWorld::Impl> scene;
    std::vector<PhysicsWorld::Impl::DynamicBox> parts;
    std::vector<JPH::Ref<JPH::TwoBodyConstraint>> joints;

    ~State() {
        std::erase(scene->effects, this);
        for (auto& joint : joints) scene->system.RemoveConstraint(joint);
        joints.clear();
        auto& bodies = scene->system.GetBodyInterface();
        for (const auto& part : parts) {
            bodies.RemoveBody(part.body);
            bodies.DestroyBody(part.body);
        }
    }
};

void PhysicsWorld::Impl::update_effects() {
    // Update has joined every job. No other thread can mutate the bodies.
    auto& bodies = system.GetBodyInterfaceNoLock();
    for (auto* effect : effects) {
        for (auto& part : effect->parts) {
            part.previous = part.current;
            bodies.GetPositionAndRotation(part.body, part.current.center, part.current.rotation);
        }
    }
}

Debris::Debris(PhysicsWorld& world, std::span<const DebrisPart> parts) : state_(std::make_unique<State>()) {
    auto& state = *state_;
    state.scene = world.impl_;
    auto& system = state.scene->system;
    auto& bodies = system.GetBodyInterface();
    state.parts.reserve(parts.size());
    state.joints.reserve(parts.size());
    for (const auto& part : parts) {
        const auto& m = part.pose.values;
        const Vec3 center{m[12],m[13],m[14]};
        const auto half = part.half_extent;
        const auto x = detail::unit_normal({m[0],m[1],m[2]});
        const auto z = detail::unit_normal(cross(x,{m[4],m[5],m[6]}));
        if (!detail::finite(center) || !detail::finite(half) || !detail::finite(part.velocity) ||
            !detail::finite(part.spin) || !detail::finite(part.pivot) || !detail::finite(z) || z == Vec3{} ||
            std::min({half.x,half.y,half.z}) <= 0 || !std::isfinite(part.mass) || part.mass <= 0 ||
            (part.parent && (*part.parent >= state.parts.size() || !(part.swing > 0 && part.swing < 3.14f) ||
                             !(part.twist > 0 && part.twist < 3.14f))))
            throw std::invalid_argument("invalid debris body or joint");

        // Orthonormalize linearly interpolated animation frames before Jolt consumes them.
        auto basis = JPH::Mat44::sIdentity();
        basis.SetAxisX(to_jolt(x));
        basis.SetAxisY(to_jolt(cross(z,x)));
        basis.SetAxisZ(to_jolt(z));
        const PhysicsWorld::Impl::BoxPose pose{to_jolt(center), basis.GetQuaternion().Normalized()};
        const float rounding = std::min({0.04f,half.x*0.5f,half.y*0.5f,half.z*0.5f});
        const JPH::ShapeRefC shape = new JPH::BoxShape(to_jolt(half),rounding);
        JPH::BodyCreationSettings settings(shape,pose.center,pose.rotation,JPH::EMotionType::Dynamic,debris_layer);
        settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
        settings.mLinearVelocity = to_jolt(part.velocity);
        settings.mAngularVelocity = to_jolt(part.spin);
        settings.mAngularDamping = 0.55f;
        settings.mRestitution = 0.24f;
        settings.mFriction = 0.68f;
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = part.mass;
        const auto activation = part.sleeping ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
        const auto id = bodies.CreateAndAddBody(settings,activation);
        if (id.IsInvalid()) throw std::runtime_error("debris body capacity exceeded");
        state.parts.push_back({id,pose,pose});
        if (!part.parent) continue;

        JPH::SwingTwistConstraintSettings joint;
        if (part.frames) {
            for (const auto& frame : *part.frames) {
                const auto t = frame.twist_axis, p = frame.plane_axis;
                if (!detail::finite(frame.pivot) || !detail::finite(t) || !detail::finite(p) ||
                    std::abs(dot(t,p))>.001f || std::abs(dot(t,t)-1)>.001f || std::abs(dot(p,p)-1)>.001f)
                    throw std::invalid_argument("invalid debris joint frame");
            }
            const auto& [parent, child] = *part.frames;
            joint.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
            joint.mPosition1 = to_jolt(parent.pivot);
            joint.mPosition2 = to_jolt(child.pivot);
            joint.mTwistAxis1 = to_jolt(parent.twist_axis);
            joint.mTwistAxis2 = to_jolt(child.twist_axis);
            joint.mPlaneAxis1 = to_jolt(parent.plane_axis);
            joint.mPlaneAxis2 = to_jolt(child.plane_axis);
        } else {
            joint.mPosition1 = joint.mPosition2 = to_jolt(part.pivot);
            joint.mTwistAxis1 = joint.mTwistAxis2 = basis.GetAxisY();
            joint.mPlaneAxis1 = joint.mPlaneAxis2 = basis.GetAxisX();
        }
        joint.mNormalHalfConeAngle = joint.mPlaneHalfConeAngle = part.swing;
        joint.mTwistMinAngle = -part.twist;
        joint.mTwistMaxAngle = part.twist;
        joint.mMaxFrictionTorque = 0.15f;
        state.joints.emplace_back(bodies.CreateConstraint(&joint,state.parts[*part.parent].body,id));
        system.AddConstraint(state.joints.back());
    }
    state.scene->effects.push_back(&state);
}

Debris::~Debris() = default;

static Mat4 rigid_matrix(Vec3 center, JPH::QuatArg rotation)
{
    const auto x = rotation.RotateAxisX();
    const auto y = rotation.RotateAxisY();
    const auto z = rotation.RotateAxisZ();
    return {{x.GetX(), x.GetY(), x.GetZ(), 0, y.GetX(), y.GetY(), y.GetZ(), 0,
        z.GetX(), z.GetY(), z.GetZ(), 0, center.x, center.y, center.z, 1}};
}

static Mat4 interpolated_box(const auto& box, float interpolation)
{
    validate_interpolation(interpolation);
    const auto center = box.previous.center + (box.current.center - box.previous.center) * interpolation;
    return rigid_matrix(from_jolt(center),box.previous.rotation.SLERP(box.current.rotation, interpolation));
}

Mat4 PhysicsWorld::kinematic_pose(std::size_t index) const
{
    const auto id = impl_->kinematic.at(index);
    if (id.IsInvalid()) throw std::invalid_argument("removed kinematic body");
    JPH::RVec3 center;
    JPH::Quat rotation;
    impl_->system.GetBodyInterface().GetPositionAndRotation(id,center,rotation);
    return rigid_matrix(from_jolt(center),rotation);
}

void Debris::capture(std::span<DebrisPart> destination) const
{
    const auto& parts = state_->parts;
    if (destination.size() != parts.size()) throw std::invalid_argument("incorrect debris part count");
    const auto& bodies = state_->scene->system.GetBodyLockInterfaceNoLock();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& pose = parts[i].current;
        const auto& body = *bodies.TryGetBody(parts[i].body);
        const auto* shape = static_cast<const JPH::BoxShape*>(body.GetShape());
        destination[i] = {rigid_matrix(from_jolt(pose.center),pose.rotation),
            from_jolt(shape->GetHalfExtent()), from_jolt(body.GetLinearVelocity()),
            from_jolt(body.GetAngularVelocity()), 1.0f / body.GetMotionProperties()->GetInverseMass()};
        destination[i].sleeping = !body.IsActive();
    }
    // Only joints need a reverse lookup. Small effects pay no storage or
    // update cost between captures. Express pivots in current world space.
    const auto index = [&](const JPH::Body* body) {
        return std::size_t(std::ranges::find(parts,body->GetID(),&PhysicsWorld::Impl::DynamicBox::body)-parts.begin());
    };
    for (const auto& joint : state_->joints) {
        const auto* link = static_cast<const JPH::SwingTwistConstraint*>(joint.GetPtr());
        const auto* child = link->GetBody2();
        auto& part = destination[index(child)];
        part.parent = index(link->GetBody1());
        part.pivot = from_jolt(child->GetCenterOfMassTransform()*link->GetLocalSpacePosition2());
        const auto local = [](const JPH::Mat44& frame) -> DebrisPart::JointFrame {
            return {from_jolt(frame.GetTranslation()),from_jolt(frame.GetAxisX()),from_jolt(frame.GetAxisZ())};
        };
        part.frames = std::array{local(link->GetConstraintToBody1Matrix()),local(link->GetConstraintToBody2Matrix())};
        part.swing = link->GetNormalHalfConeAngle();
        part.twist = link->GetTwistMaxAngle();
    }
}

struct SpringBody::State {
    std::shared_ptr<PhysicsWorld::Impl> scene;
    PhysicsWorld::Impl::DynamicBox box;
    JPH::Ref<JPH::SixDOFConstraint> spring;

    ~State() {
        if (box.body.IsInvalid()) return;
        std::erase(scene->springs, &box);
        if (spring) scene->system.RemoveConstraint(spring);
        spring = nullptr;
        auto& bodies = scene->system.GetBodyInterface();
        bodies.RemoveBody(box.body);
        bodies.DestroyBody(box.body);
    }
};

SpringBody::SpringBody(PhysicsWorld& world, Vec3 half, float mass, float frequency, float damping) :
    state_(std::make_unique<State>())
{
    if (!detail::finite(half) || std::min({half.x,half.y,half.z}) <= 0 || !std::isfinite(mass) ||
        mass <= 0 || !std::isfinite(damping) || damping < 0 ||
        !(frequency > 0 && frequency < 0.5f * PhysicsWorld::ticks_per_second))
        throw std::invalid_argument("invalid spring body dimensions, mass or spring settings");

    auto& state = *state_;
    state.scene = world.impl_;
    auto& system = state.scene->system;
    auto& bodies = system.GetBodyInterface();
    const auto zero = JPH::RVec3::sZero();
    const auto identity = JPH::Quat::sIdentity();
    const JPH::ShapeRefC shape = new JPH::BoxShape(to_jolt(half), 0);
    JPH::BodyCreationSettings settings(shape,zero,identity,JPH::EMotionType::Dynamic,spring_layer);
    settings.mGravityFactor = 0;
    settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    settings.mMassPropertiesOverride.mMass = mass;
    const auto id = bodies.CreateAndAddBody(settings,JPH::EActivation::DontActivate);
    if (id.IsInvalid()) throw std::runtime_error("spring body capacity exceeded");
    state.box = {id,{zero,identity},{zero,identity}};

    // A fixed world anchor in local space keeps the spring independent of
    // locomotion. No extra kinematic anchor body is needed for each spring.
    JPH::SixDOFConstraintSettings joint;
    for (auto& motor : joint.mMotorSettings) motor = JPH::MotorSettings(frequency,damping);
    state.spring = static_cast<JPH::SixDOFConstraint*>(bodies.CreateConstraint(&joint,JPH::BodyID(),id));
    for (int axis = 0; axis < JPH::SixDOFConstraint::EAxis::Num; ++axis)
        state.spring->SetMotorState(static_cast<JPH::SixDOFConstraint::EAxis>(axis),JPH::EMotorState::Position);
    system.AddConstraint(state.spring);
    state.scene->springs.push_back(&state.box);
}

SpringBody::~SpringBody() = default;

void SpringBody::apply_impulse(Vec3 impulse, Vec3 point)
{
    if (!detail::finite(impulse) || !detail::finite(point)) throw std::invalid_argument("nonfinite spring impulse");
    state_->scene->system.GetBodyInterface().AddImpulse(state_->box.body,to_jolt(impulse),to_jolt(point));
}

Mat4 SpringBody::transform(float interpolation) const
{
    return interpolated_box(state_->box, interpolation);
}

bool SpringBody::active() const
{
    return state_->scene->system.GetBodyInterface().IsActive(state_->box.body);
}

RigidMotion SpringBody::capture() const
{
    const auto& box = state_->box;
    JPH::Vec3 linear, angular;
    state_->scene->system.GetBodyInterface().GetLinearAndAngularVelocity(box.body,linear,angular);
    return {rigid_matrix(from_jolt(box.current.center),box.current.rotation),
            from_jolt(linear),from_jolt(angular),active()};
}

void SpringBody::restore(const RigidMotion& motion)
{
    if (!detail::finite(motion.velocity) || !detail::finite(motion.spin))
        throw std::invalid_argument("nonfinite spring velocity");
    auto& box = state_->box;
    auto& bodies = state_->scene->system.GetBodyInterface();
    const auto pose = PhysicsWorld::Impl::rigid_pose(motion.pose);
    bodies.SetPositionRotationAndVelocity(box.body,pose.center,pose.rotation,to_jolt(motion.velocity),to_jolt(motion.spin));
    if (motion.active) bodies.ActivateBody(box.body);
    else bodies.DeactivateBody(box.body);
    box.previous = box.current = pose;
}

Mat4 PhysicsWorld::box_transform(std::size_t index, float interpolation) const
{
    return interpolated_box(impl_->boxes.at(index), interpolation);
}

Vec3 Debris::center(std::size_t index) const
{
    return from_jolt(state_->parts.at(index).current.center);
}

void Debris::add_velocity(std::size_t index, Vec3 linear, Vec3 angular)
{
    if (!detail::finite(linear) || !detail::finite(angular))
        throw std::invalid_argument("nonfinite debris velocity");
    const auto id = state_->parts.at(index).body;
    state_->scene->system.GetBodyInterface().AddLinearAndAngularVelocity(id, to_jolt(linear), to_jolt(angular));
}

Mat4 Debris::transform(std::size_t index, float interpolation) const
{
    return interpolated_box(state_->parts.at(index), interpolation);
}

} // namespace simplegl
