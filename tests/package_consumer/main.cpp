#include <simplegl/simplegl.hpp>
#include <cstdio>
#if defined(SIMPLEGL_CONSUMER_3D) || defined(SIMPLEGL_CONSUMER_PHYSICS)
#include <simplegl/mesh3d.hpp>
#endif
#if defined(SIMPLEGL_CONSUMER_PHYSICS)
#include <simplegl/physics.hpp>
#endif
#if defined(SIMPLEGL_CONSUMER_TEXT)
#include <simplegl/font.hpp>
#endif
#if defined(SIMPLEGL_CONSUMER_AUDIO)
#include <simplegl/audio.hpp>
#include <array>
#endif

int main() {
#if defined(SIMPLEGL_CONSUMER_PHYSICS)
    const simplegl::MeshData floor{
        .vertices = {{{-5, 0, -5}}, {{-5, 0, 5}}, {{5, 0, 5}}, {{5, 0, -5}}},
        .indices = {0, 1, 2, 0, 2, 3},
    };
    simplegl::PhysicsWorld world(floor, simplegl::TrainingCourse(0), {0, 0, 0});
    world.step({1, 0, 0});
    if (world.pose(1).feet.x <= 0) return 1;
#endif
#if defined(SIMPLEGL_CONSUMER_AUDIO)
    simplegl::AudioEngine audio({.device = false});
    auto sound = audio.create_sound(std::array<float, 4>{0, 0.1f, 0.2f, 0}, 1, 48000);
    sound.play();
    std::array<float, 16> samples{};
    audio.render(samples);
#endif
    simplegl::Renderer renderer({.size = {32, 32}, .vsync = false, .hidden = true,
#if defined(SIMPLEGL_CONSUMER_3D)
        .depth_buffer = true
#endif
    });
    const auto image = renderer.load_texture(SIMPLEGL_CONSUMER_IMAGE);
    auto canvas = renderer.create_render_texture({32, 32}, {
#if defined(SIMPLEGL_CONSUMER_3D)
        .depth_buffer = true
#endif
    });
#if defined(SIMPLEGL_CONSUMER_3D)
    simplegl::Renderer3D scene(renderer);
    auto mesh = scene.create_mesh(simplegl::load_gltf(SIMPLEGL_CONSUMER_GLTF));
#endif
#if defined(SIMPLEGL_CONSUMER_TEXT)
    simplegl::Font font(renderer, SIMPLEGL_CONSUMER_FONT, {.pixel_size = 12, .characters = U"A"});
#endif
    renderer.begin(canvas);
#if defined(SIMPLEGL_CONSUMER_3D)
    scene.draw(mesh, {});
#endif
    renderer.fill_rect({0, 0, 16, 16}, {255, 0, 0, 255});
#if defined(SIMPLEGL_CONSUMER_TEXT)
    font.draw(renderer, "A", {16, 0});
#endif
    renderer.end();
    simplegl::Sprite composite(canvas.texture());
    simplegl::Sprite from_file(image);
    from_file.position = {24, 24};
    from_file.scale = {4, 4};
    from_file.tint = {255, 200, 150, 180};
    renderer.begin();
    renderer.draw(composite);
    renderer.draw(from_file);
    renderer.end();
    if (renderer.stats().rendered != 2) return 1;
    std::puts("PASS installed simplegl package");
    return 0;
}
