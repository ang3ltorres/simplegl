#include <simplegl/height_field.hpp>
#include <simplegl/physics.hpp>
#include <simplegl/simulation_math.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>

using namespace simplegl;

int main() {
    if (sim::atan2(0, 0) != 0 || sim::hypot(3, 4, 12) != 13)
        throw std::runtime_error("invalid stationary heading or vector length");
    for (float angle : {-2.9f, -1.0f, 0.f, 0.5f, 2.5f}) {
        const auto [s, c] = sim::sincos(angle);
        if (std::abs(s - std::sin(angle)) > 1e-5f || std::abs(c - std::cos(angle)) > 1e-5f ||
            std::abs(sim::atan2(s, c) - angle) > 1e-5f ||
            std::abs(sim::atan(angle) - std::atan(angle)) > 1e-5f ||
            std::abs(sim::asin(s) - std::asin(s)) > 1e-5f)
            throw std::runtime_error("simulation trigonometry changed quadrant");
    }

    // Terrain and rigid transforms must also link with the 3D renderer disabled.
    const MeshData floor = HeightField({-5,0,-5}, 2, 2, 10, {0,0,0,0}).mesh();
    PhysicsWorld world(floor);
    // Recreate only the live colliders, in a different order. Existing
    // exclusions and subsequent additions must keep the historical handles.
    {
        PhysicsWorld scene(floor);
        const auto first = scene.add_kinematic_box({2,1,0}, {.4f,.4f,.4f});
        (void)scene.add_kinematic_box({-2,1,0}, {.4f,.4f,.4f});
        const auto tilted = translation({2,1,0}) * rotation_x(.15f);
        scene.set_kinematic_pose(first,tilted);
        const std::array<std::size_t,2> duplicate{4,4};
        try {
            scene.restore_kinematic_handles(duplicate,5);
            throw std::runtime_error("accepted duplicate handles");
        } catch (const std::invalid_argument&) {}
        if (scene.kinematic_count()!=2) throw std::runtime_error("failed remap changed handles");
        std::optional<std::size_t> hit;
        if (!scene.cast_ray({2,3,0},{0,-2,0},&hit) || hit!=first)
            throw std::runtime_error("failed remap changed ray results");
        const std::array<std::size_t,2> ids{4,1};
        scene.restore_kinematic_handles(ids,7);
        if (!scene.cast_ray({2,3,0},{0,-2,0},&hit) || hit!=4 ||
            scene.cast_ray({2,3,0},{0,-2,0},nullptr,ids) ||
            scene.add_kinematic_box({0,1,3}, {.4f,.4f,.4f})!=7)
            throw std::runtime_error("lost historical handles or holes");
        const auto pose = scene.kinematic_pose(4);
        for (unsigned i=0;i<16;++i)
            if (std::abs(pose.values[i]-tilted.values[i])>1e-5f)
                throw std::runtime_error("lost kinematic rotation");
    }
    {
        PhysicsWorld copy(floor);
        Character original(world, {0,0,0}), restored(copy, {2,0,1});
        original.set_collision_groups(19);
        original.move({2,0,0},true);
        restored.restore(original.capture());
        for (unsigned i=0;i<25;++i) {
            world.step();
            copy.step();
            if (i==7) {
                if (original.feet().y<=.1f) throw std::runtime_error("jump test never left floor");
                restored.respawn({1,0,1});
                restored.restore(original.capture());
            }
            if (original.feet()!=restored.feet() || original.feet(0)!=restored.feet(0) ||
                restored.capture().groups!=19) throw std::runtime_error("lost jump or motion");
        }
        original.set_external_position({1,2,1});
        restored.restore(original.capture());
        copy.step();
        if (restored.feet()!=original.feet()) throw std::runtime_error("external control lost");
        SpringBody a(world,{1,.7f,2},100,3,.54f), b(copy,{1,.7f,2},100,3,.54f);
        const auto rest = b.capture();
        a.apply_impulse({0,0,250},{0,1,0});
        world.step();
        b.restore(a.capture());
        if (!b.active() || b.capture().velocity!=a.capture().velocity ||
            b.capture().spin!=a.capture().spin || b.transform().values[14]!=a.transform().values[14])
            throw std::runtime_error("spring momentum lost");
        b.restore(rest);
        if (b.active()) throw std::runtime_error("resting spring activated");
    }

    // Movement groups are independent of ray visibility. A change in
    // access while touching the barrier must take effect on the next step.
    {
        const auto barrier = world.add_kinematic_box({0,1,0}, {3,1,.2f}, false, 1u|4u);
        Character allowed(world, {-1,0,-2}), blocked(world, {1,0,-2});
        allowed.set_collision_groups(4);
        blocked.set_collision_groups(2);
        for (int i=0; i<60; ++i) {
            allowed.move({0,0,4});
            blocked.move({0,0,4});
            world.step();
        }
        if (allowed.feet().z<1 || blocked.feet().z>-.4f || world.cast_ray({0,1,-1},{0,0,2})) return 1;
        if (blocked.blocking_box({0,0,4})!=barrier || allowed.blocking_box({0,0,4}) ||
            blocked.blocking_box({0,0,-1}) || blocked.blocking_box({}))
            throw std::runtime_error("incorrect directional contact for a ray-invisible barrier");
        const auto stopped = blocked.capture();
        if (stopped.contacts.empty()) throw std::runtime_error("missing contact with barrier");
        blocked.respawn({1,0,-4});
        blocked.restore(stopped);
        if (blocked.blocking_box({0,0,4})!=barrier || blocked.blocking_box({0,0,-1}))
            throw std::runtime_error("restored barrier lost its contact plane");
        blocked.set_collision_groups(1);
        if (blocked.blocking_box({0,0,1})) throw std::runtime_error("ignored barrier still blocks the capsule");
        for (int i=0; i<30; ++i) { blocked.move({0,0,4}); world.step(); }
        if (blocked.feet().z<1) return 1;
        world.remove_kinematic_box(barrier);
    }
    // The upper rail touches the capsule above the point a waist-high ray
    // tests. The compound's public handle must survive this distinction.
    {
        const auto rail = world.add_kinematic_box({0,0,0}, {1,.1f,.1f});
        const std::array parts{
            ColliderBox{translation({0,1.35f,0}), {2,.08f,.15f}},
            ColliderBox{translation({-2,.7f,0}), {.1f,.7f,.1f}}
        };
        world.set_kinematic_boxes(rail,parts);
        Character walker(world, {0,0,-2});
        const auto walk = [&] {
            for (int i=0;i<60;++i) { walker.move({0,0,4}); world.step(); }
            if (walker.blocking_box({0,0,1})!=rail || world.cast_ray({0,.8f,-1},{0,0,2}))
                throw std::runtime_error("missed an upper contact on a compound body");
        };
        walk();
        walker.set_external_position({0,0,-2});
        if (walker.blocking_box({0,0,1})) throw std::runtime_error("external character retained a contact");
        walker.respawn({0,0,-2});
        if (walker.blocking_box({0,0,1})) throw std::runtime_error("respawn retained a contact");
        walk();
        world.remove_kinematic_box(rail);
        const auto replacement = world.add_kinematic_box({3,1,0}, {.1f,1,.1f});
        if (walker.blocking_box({0,0,1})) throw std::runtime_error("removed rail reported as a new box");
        world.remove_kinematic_box(replacement);
    }
    // At a corner choose the face opposing the requested movement, even
    // when the controller reports both contacts in the same step.
    {
        const auto right = world.add_kinematic_box({1,1,0}, {.1f,1,2});
        const auto end = world.add_kinematic_box({0,1,1}, {2,1,.1f});
        Character walker(world, {-1,0,-1});
        for (int i=0;i<60;++i) { walker.move({3,0,3}); world.step(); }
        if (walker.blocking_box({2,0,1})!=right || walker.blocking_box({1,0,2})!=end ||
            walker.blocking_box({-1,0,-1}))
            throw std::runtime_error("wrong contact at a corner");
        world.remove_kinematic_box(right);
        world.remove_kinematic_box(end);
    }
    // Both arms of a bent obstacle must retain the same ray handle. Replacing
    // the shape must also update the broad phase and leave the origin fixed.
    {
        const auto id = world.add_kinematic_box({1,1,0}, {.2f,.2f,.2f});
        std::array parts{
            ColliderBox{translation({-1,0,0}), {1,.75f,.25f}},
            ColliderBox{translation({1,0,1})*rotation_y(-.78539816f), {1.45f,.75f,.25f}}
        };
        world.set_kinematic_boxes(id,parts);
        const auto test = [&](float x, float z, bool expected, bool exclude = false) {
            std::optional<std::size_t> hit;
            const std::span<const std::size_t> ignore(&id,exclude ? 1u : 0u);
            auto fraction = world.cast_ray({x,3,z},{0,-2.9f,0},&hit,ignore);
            if (bool(fraction)!=expected || (expected && hit!=id))
                throw std::runtime_error("compound body returned wrong ray hit");
        };
        test(-.8f,0,true);
        test(2.8f,1.8f,true);
        test(2.8f,1.8f,false,true);
        test(2.8f,.2f,false);
        parts[1].half_extent.x = 0;
        try {
            world.set_kinematic_boxes(id,parts);
            throw std::runtime_error("accepted an empty box");
        } catch (const std::invalid_argument&) {}
        test(2.8f,1.8f,true);
        world.set_kinematic_boxes(id,std::span(parts).first(1));
        test(2.8f,1.8f,false);
        test(-.8f,0,true);
        world.set_kinematic_pose(id,{2,1,0},0);
        test(-.8f,0,false);
        test(1,0,true);
        world.remove_kinematic_box(id);
        test(1,0,false);
    }
    constexpr CharacterCapsule small{0.88f, 0.17f};
    constexpr CharacterCapsule large{2.15f, 0.42f};
    Character actor(world, {0, 0.1f, 0}, small);
    for (int i = 0; i < 60; ++i) world.step();
    const auto feet = actor.feet();
    const auto ceiling = world.add_kinematic_box({0, 1.3f, 0}, {1, 0.1f, 1});
    std::optional<std::size_t> body;
    if (!world.cast_ray({0, 3, 0}, {0, -4, 0}, &body) || body != ceiling)
        throw std::runtime_error("ray did not identify the kinematic box");
    const auto roof = world.add_kinematic_box({0, 2, 0}, {1, .1f, 1});
    const std::array ignored{roof, ceiling};
    if (!world.cast_ray({0,3,0}, {0,-4,0}, &body, std::span(ignored).first(1)) || body != ceiling)
        throw std::runtime_error("ray skipped a non-excluded box");
    const auto ground = world.cast_ray({0,3,0}, {0,-4,0}, &body, ignored);
    if (!ground || body || std::abs(*ground-.75f)>.001f)
        throw std::runtime_error("filtered ray did not reach terrain");
    world.remove_kinematic_box(roof);
    if (!world.cast_ray({2, 3, 0}, {0, -4, 0}, &body) || body)
        throw std::runtime_error("static terrain retained a stale box index");
    if (actor.try_set_capsule(large) || actor.capsule() != small || actor.feet() != feet)
        throw std::runtime_error("blocked resize changed the character");

    // Externally supplied dimensions must be accepted even under the ceiling.
    actor.set_external_position(feet, large);
    if (actor.capsule() != large) throw std::runtime_error("external size was ignored");
    world.remove_kinematic_box(ceiling);
    // Reuse the small live body pool many times. A ray from a destroyed
    // vehicle still excludes its old handles, never the replacement body.
    for (int i = 0; i < 1024; ++i) {
        const auto slot = world.add_kinematic_box({2, 1, 2}, {.5f, .5f, .5f});
        if (!world.cast_ray({2, 3, 2}, {0, -4, 0}, &body, ignored) || body != slot)
            throw std::runtime_error("reused body slot returned a stale handle");
        world.move_kinematic_box(slot, {2, 2, 2}, 0);
        world.move_kinematic_box(slot, {2, 1, 2}, 0);
        if (i % 2) world.set_kinematic_pose(slot, {2, 1, 2}, 0);
        world.remove_kinematic_box(slot);
    }
    if (!world.cast_ray({2, 3, 2}, {0, -4, 0}, &body) || body)
        throw std::runtime_error("terrain acquired a removed platform handle");
    actor.move({});
    world.step();
    if (std::abs(actor.feet().y - feet.y) > 0.01f || !actor.try_set_capsule(small))
        throw std::runtime_error("resize shifted the feet");

    for (auto invalid : {CharacterCapsule{1, 0}, CharacterCapsule{1, 0.5f},
                         CharacterCapsule{std::numeric_limits<float>::infinity(), 0.2f}}) {
        try {
            (void)actor.try_set_capsule(invalid);
            throw std::runtime_error("invalid dimensions accepted");
        } catch (const std::invalid_argument&) {
            if (actor.capsule() != small) throw std::runtime_error("invalid resize changed the shape");
        }
    }

    // Exercise more sizes than the shape cache holds while a second actor uses the original.
    Character other(world, {3, 0, 0}, small);
    for (int i = 0; i < 24; ++i) {
        if (!actor.try_set_capsule({1.0f + 0.04f * static_cast<float>(i), 0.22f}))
            throw std::runtime_error("unobstructed resize failed");
        world.step();
    }
    if (other.capsule() != small || std::abs(other.feet().y - feet.y) > 0.01f)
        throw std::runtime_error("shared shape changed during resize");

    // Idle capsules must still notice bodies entering their neighbourhood.
    // Use a body excluded from ray casts to exercise both moving object layers.
    {
        PhysicsWorld scene(floor);
        Character sentry(scene, {0,.1f,0});
        const auto settle = [&] {
            for (int i=0; i<90; ++i) {
                sentry.move({});
                scene.step();
            }
        };
        settle();
        const auto rest = sentry.capture();
        const auto wall = scene.add_kinematic_box({4,1,0},{.4f,1,1},false);
        scene.step();
        scene.set_kinematic_pose(wall, {.5f,1,0}, 0);
        scene.step();
        if (sentry.feet().x >= -.001f) throw std::runtime_error("idle character ignored a moving wall");
        scene.remove_kinematic_box(wall);
        sentry.restore(rest);
        Character remote(scene, {3,0,1});
        remote.set_external_position({3,0,1});
        settle();
        remote.set_external_position({-.4f,0,0});
        scene.step();
        if (sentry.feet().x <= .001f) throw std::runtime_error("idle character ignored a remote neighbour");
        remote.set_external_position({3,0,1});
        sentry.respawn({0,0,0});
        settle();
        sentry.move({1,0,0},true);
        scene.step();
        if (sentry.feet().x <= 0 || sentry.feet().y <= rest.position.y)
            throw std::runtime_error("idle character dropped the first jump or movement command");
    }

    // A remote actor moves without integration. Reposition and resize it,
    // then destroy a different entry to exercise cached bounds and ordering.
    {
        PhysicsWorld room(floor);
        Character runner(room, {-2, 0, 0});
        auto temporary = std::make_unique<Character>(room, Vec3{0, 0, -3});
        // Removing 'temporary' shifts the blocker from slot 128 to 127.
        // Some spectators share the runner's buckets from another floor
        // or one full grid period away. Neither may block its movement.
        std::array<std::unique_ptr<Character>,126> spectators;
        for (unsigned i=0; i<spectators.size(); ++i) {
            const Vec3 position{float(i%7)-3, i%2 ? -10.f : 0.f, i%2 ? 0.f : -512.f};
            spectators[i] = std::make_unique<Character>(room,position);
            spectators[i]->set_external_position(position);
        }
        Character blocker(room, {3, 0, -4}, small);
        blocker.set_external_position({0, 0, 0}, large);
        temporary.reset();
        for (int i=0; i<15; ++i) room.step();
        runner.move({180,0,0});
        room.step();
        if (runner.feet().x > -.7f || runner.feet().x < -1)
            throw std::runtime_error("fast sweep missed a resized remote character");
        blocker.set_external_position({3,0,4});
        runner.move({120,0,0});
        room.step();
        if (runner.feet().x < 1) throw std::runtime_error("teleport left a stale collision proxy");
        blocker.respawn({2.5f,0,0});
        runner.move({60,0,0});
        room.step();
        if (runner.feet().x > 1.8f) throw std::runtime_error("respawned character missed by sweep");
    }

    // Movement validation looks slightly beyond the end of a sweep.
    // Check an oblique approach with an endpoint inside that padding.
    {
        PhysicsWorld room(floor);
        Character runner(room, {-2,0,0});
        Character otherPlayer(room, {.693f-3.8f/60,0,.02f+2.98f/60});
        otherPlayer.move({3.8f,0,-2.98f});
        room.step();
        runner.respawn({0,0,0});
        runner.move({3.8f,0,2.98f});
        room.step();
        if (runner.feet().x >= .062f)
            throw std::runtime_error("character sweep lost contact at the padding limit");
    }

    // A local spring follows the 60 Hz step even without a dynamic box,
    // moving platform or debris. An off-center shot must rotate and translate.
    for (int i = 0; i < 40; ++i) {
        SpringBody mount(world, {1,0.7f,2}, 100, 3, .54f);
        if (mount.active()) throw std::runtime_error("spring woke without an impulse");
        if (world.cast_ray({0,1,0},{0,-.8f,0})) throw std::runtime_error("ray hit a local spring");
        mount.apply_impulse({0,0,250}, {0,1,0});
        world.step();
        if (mount.transform(0).values[14] != 0 || mount.transform().values[14] <= 0 ||
            mount.transform().values[6] <= 0) throw std::runtime_error("off-center spring impulse lost");
        for (int t = 0; t < 120; ++t) world.step();
        if (mount.active() || std::abs(mount.transform().values[14]) > .001f)
            throw std::runtime_error("spring failed to settle");
    }
    const auto tilted = world.add_kinematic_box({0,3,0},{1,.1f,1});
    world.move_kinematic_box(tilted, translation({0,3,0})*rotation_x(.24f));
    world.step();
    const auto north = world.cast_ray({0,5,-.6f},{0,-3,0});
    const auto south = world.cast_ray({0,5,.6f},{0,-3,0});
    if (!north || !south || *north>=*south) throw std::runtime_error("tilted box collision is flat");
    world.remove_kinematic_box(tilted);
    // Detached bodies collide with terrain without taking part in gameplay rays.
    DebrisPart root;
    root.pose.values[13] = 2;
    root.half_extent = {0.2f,0.2f,0.2f};
    DebrisPart link = root;
    link.pose.values[13] = 2.5f;
    link.parent = 0;
    link.pivot = {0,2.25f,0};
    link.spin = {1,0,3};
    {
        Debris source(world, std::array{root,link});
        for (int tick=0;tick<10;++tick) world.step();
        std::array<DebrisPart,2> parts;
        source.capture(parts);
        if (parts[0].parent || parts[1].parent!=0 || !parts[1].frames || parts[0].velocity.y>=0 ||
            parts[1].half_extent!=link.half_extent || parts[1].pivot==link.pivot)
            throw std::runtime_error("lost debris joint or motion");
        Debris copy(world,parts);
        if (source.center(1)!=copy.center(1)) throw std::runtime_error("lost debris pose");
        world.step();
        if (copy.center(1).y>=parts[1].pose.values[13]) throw std::runtime_error("lost falling motion");
    }
    for (int repeat = 0; repeat < 20; ++repeat) {
        Debris parts(world, std::array{root,link});
        if (world.cast_ray({0,3,0}, {0,-2,0})) throw std::runtime_error("ray hit visual debris");
        world.step();
        if (parts.transform(0,0).values[13] != 2) throw std::runtime_error("lost initial pose");
        for (int tick = 0; tick < 120; ++tick) world.step();
        const float height = parts.transform(0).values[13];
        if (!(height > 0.1f && height < 1)) throw std::runtime_error("debris did not land");
    }

    {
        Debris settled(world, std::array{root});
        for (int tick = 0; tick < 240; ++tick) world.step();
        const auto rest = settled.center(0);
        std::array<DebrisPart,1> saved;
        settled.capture(saved);
        if (!saved[0].sleeping) throw std::runtime_error("lost sleeping state");
        Debris restored(world,saved);
        world.step();
        if (restored.center(0)!=rest) throw std::runtime_error("restored debris woke up");
        settled.add_velocity(0, {2,6,0}, {0,0,3});
        settled.add_velocity(0, {2,0,0});
        for (int tick = 0; tick < 12; ++tick) world.step();
        const auto delta = settled.center(0) - rest;
        if (delta.x < .7f || delta.y < .65f || std::abs(settled.transform(0).values[1]) < .2f)
            throw std::runtime_error("sleeping debris did not respond to added motion");
    }

    // Cross the parallel solve threshold, retire the whole batch and step
    // the same world again. The serial and parallel paths must agree.
    PhysicsWorld busy(256, floor), serial(256, floor);
    std::array<DebrisPart, 200> burst;
    for (unsigned i = 0; i < burst.size(); i += 2) {
        burst[i] = root;
        burst[i+1] = link;
        burst[i+1].parent = i;
    }
    {
        Debris many(busy, burst);
        Debris reference(serial, std::array{root,link});
        for (int i = 0; i < 120; ++i) {
            busy.step();
            serial.step();
            // Jolt uses body IDs to order simultaneous contacts. Compare
            // the same pair of IDs in both worlds, including on landing.
            for (unsigned j = 0; j < 2; ++j)
                if (many.transform(j).values != reference.transform(j).values)
                    throw std::runtime_error("debris result differs between job systems");
        }
        for (unsigned j = 0; j < burst.size(); j += 2) {
            const float height = many.transform(j).values[13];
            if (!(height > 0.1f && height < 1)) throw std::runtime_error("debris burst did not land");
        }
    }
    busy.step();
}
