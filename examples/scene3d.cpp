#include <simplegl/font.hpp>
#include <simplegl/mesh3d.hpp>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace simplegl;

void capture(Renderer& renderer, const char* path) {
    const auto size = renderer.framebuffer_size();
    std::vector<Color> pixels(static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height));
    renderer.read_pixels(pixels);
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
        SDL_CreateSurfaceFrom(size.width, size.height, SDL_PIXELFORMAT_RGBA32,
            pixels.data(), size.width * static_cast<int>(sizeof(Color))), SDL_DestroySurface);
    if (!surface || !SDL_SaveBMP(surface.get(), path)) throw std::runtime_error(SDL_GetError());
}

int positive_integer(std::string_view value) {
    int result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size() || result <= 0) {
        throw std::invalid_argument("--frames requires a positive integer");
    }
    return result;
}
}

int main(int argc, char** argv) {
    try {
        int frame_limit = 0;
        bool hidden = false;
        bool lit = true;
        const char* screenshot = nullptr;
        const char* custom_model = nullptr;
        for (int argument = 1; argument < argc; ++argument) {
            const std::string_view option(argv[argument]);
            if (option == "--hidden") hidden = true;
            else if (option == "--unlit") lit = false;
            else if (option == "--frames" && argument + 1 < argc) frame_limit = positive_integer(argv[++argument]);
            else if (option == "--screenshot" && argument + 1 < argc) screenshot = argv[++argument];
            else if (option == "--gltf" && argument + 1 < argc) custom_model = argv[++argument];
            else {
                std::fprintf(stderr, "usage: simplegl_scene3d [--gltf FILE.gltf|FILE.glb] [--unlit] [--hidden] [--frames N] [--screenshot FILE.bmp]\n");
                return 2;
            }
        }
        Renderer renderer({.title = "simplegl Color Garden | Arrows orbit | Scroll zoom | Space pause | Escape quit",
            .size = {1100, 720}, .batch_capacity = 512, .vsync = frame_limit == 0,
            .hidden = hidden, .depth_buffer = true});
        Renderer3D scene(renderer);
        const char* base = SDL_GetBasePath();
        if (!base) throw std::runtime_error(SDL_GetError());
        const std::string assets = std::string(base) + "assets/scene3d/";
        // CPU parse arrays die after each upload. Geometry stays on the GPU and
        // the cube buffer is reused for all box/pillar instances below.
        const GltfOptions import_options{.load_normals = lit};
        auto cube = scene.create_mesh(load_gltf((assets + "cube.glb").c_str(), import_options));
        auto pyramid = scene.create_mesh(load_gltf((assets + "pyramid.glb").c_str(), import_options));
        auto floor = scene.create_mesh(load_gltf((assets + "floor.glb").c_str(), import_options));
        Mesh3D imported;
        Mat4 imported_transform;
        if (custom_model) {
            const auto data = load_gltf(custom_model, import_options);
            const Vec3 extent = data.bounds.max - data.bounds.min;
            const float largest = std::max({extent.x, extent.y, extent.z});
            if (!std::isfinite(largest) || largest <= 1e-6f) throw std::runtime_error("custom glTF model has degenerate bounds");
            const float scale = 2.5f / largest;
            const Vec3 center = (data.bounds.max + data.bounds.min) * 0.5f;
            imported_transform = translation({0, extent.y * scale / 2, 0}) *
                scaling({scale, scale, scale}) * translation(center * -1);
            imported = scene.create_mesh(data);
        }
        const std::string font_path = std::string(base) + "assets/COMIC.TTF";
        Font title(renderer, font_path.c_str(), {.pixel_size = 24, .characters = U"COLOR GARDEN"});
        Font help(renderer, font_path.c_str(), {.pixel_size = 14,
            .characters = U"ABCDEFGHIJKLMNOPQRSTUVWXYZ"});
        const float start_azimuth = imported ? 0.4f : 0.65f;
        const float start_elevation = imported ? 0.27f : 0.52f;
        const float start_distance = imported ? 6.0f : 10.0f;
        const float focus_height = imported ? 1.15f : 0.5f;
        constexpr PhongLighting plastic{
            .toward_light = {0.9f, 1.4f, 1.8f},
            .light_color = {255, 242, 224, 255},
            .ambient = 0.27f, .diffuse = 0.88f, .specular = 0.74f, .shininess = 14.0f
        };
        auto matte = plastic;
        matte.specular = 0.025f;
        matte.diffuse = 0.68f;
        float azimuth = start_azimuth;
        float elevation = start_elevation;
        float distance = start_distance;
        float time = 0;
        bool paused = false;
        bool running = true;
        int frames = 0;
        auto previous = SDL_GetTicksNS();
        while (running && (frame_limit == 0 || frames < frame_limit)) {
            const auto frame_start = SDL_GetTicksNS();
            const float delta = frame_limit != 0 ? 1.0f / 60 :
                std::min(0.1f, static_cast<float>(static_cast<double>(frame_start - previous) * 1e-9));
            previous = frame_start;
            SDL_Event event;
            while (renderer.poll_event(event)) {
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
                else if (event.type == SDL_EVENT_MOUSE_WHEEL) distance = std::clamp(distance - event.wheel.y * 0.6f, 4.0f, 20.0f);
                else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                    if (event.key.scancode == SDL_SCANCODE_ESCAPE) running = false;
                    else if (event.key.scancode == SDL_SCANCODE_SPACE) paused = !paused;
                    else if (event.key.scancode == SDL_SCANCODE_R) {
                        azimuth = start_azimuth;
                        elevation = start_elevation;
                        distance = start_distance;
                        time = 0;
                    }
                }
            }
            if (!running) break;
            const bool* keys = SDL_GetKeyboardState(nullptr);
            azimuth += (static_cast<float>(keys[SDL_SCANCODE_RIGHT]) - static_cast<float>(keys[SDL_SCANCODE_LEFT])) * delta;
            elevation = std::clamp(elevation + (static_cast<float>(keys[SDL_SCANCODE_UP]) -
                static_cast<float>(keys[SDL_SCANCODE_DOWN])) * delta, 0.15f, 1.2f);
            if (!paused) time += delta;
            renderer.begin({17, 25, 38, 255});
            const auto frame = renderer.framebuffer_size();
            const Vec3 eye{std::sin(azimuth) * std::cos(elevation) * distance,
                focus_height + std::sin(elevation) * distance, std::cos(azimuth) * std::cos(elevation) * distance};
            const Mat4 camera = perspective(0.85f, static_cast<float>(frame.width) / static_cast<float>(frame.height),
                                             0.1f, 80.0f) * look_at(eye, {0, focus_height, 0});
            const auto draw = [&](const Mesh3D& mesh, const Mat4& model, Color tint = {}, bool cull = true) {
                if (lit) scene.draw_lit(mesh, model, camera, eye, plastic, tint, cull);
                else scene.draw(mesh, camera * model, tint, cull);
            };
            if (lit) scene.draw_lit(floor, {}, camera, eye, matte, {}, true);
            else scene.draw(floor, camera, {}, true);
            if (imported) draw(imported, rotation_y(time * 0.25f) * imported_transform, {}, false);
            else {
                draw(cube, translation({-2.1f, 0.8f, 0.7f}) * rotation_y(0.3f + time * 0.3f) *
                    scaling({1.6f, 1.6f, 1.6f}));
                draw(pyramid, translation({0, 0, -0.7f}) * rotation_y(time * -0.2f) *
                    scaling({1.35f, 1.35f, 1.35f}));
                draw(cube, translation({2.1f, 0.65f, 0.8f}) * rotation_y(-0.4f - time * 0.35f) *
                    scaling({1.3f, 1.3f, 1.3f}), {255, 180, 220, 255});
                constexpr std::array<Vec3, 4> pillars{{{-3, 0.45f, -3}, {3, 0.7f, -3}, {-3, 0.3f, 3}, {3, 0.55f, 3}}};
                for (const auto p : pillars) {
                    draw(cube, translation(p) * scaling({0.5f, p.y * 2, 0.5f}));
                }
            }
            renderer.set_view({0, 0, 1100, 720});
            renderer.set_blend(Blend::alpha);
            title.draw(renderer, "COLOR GARDEN", {28, 18}, {230, 239, 249, 255});
            help.draw(renderer, "ARROWS ORBIT   SCROLL ZOOM   SPACE PAUSE   R RESET   ESC QUIT",
                      {28, 684}, {155, 177, 196, 255});
            if (screenshot) capture(renderer, screenshot);
            renderer.end();
            ++frames;
            if (screenshot) break;
            if (frame_limit == 0 && !renderer.vsync_enabled()) {
                constexpr Uint64 budget = 1'000'000'000 / 60;
                const auto spent = SDL_GetTicksNS() - frame_start;
                if (spent < budget) SDL_DelayNS(budget - spent);
            }
        }
        std::printf("3D scene: %d frames, %llu triangles, %llu draw calls in last frame\n", frames,
            static_cast<unsigned long long>(renderer.stats().triangles),
            static_cast<unsigned long long>(renderer.stats().draw_calls));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "3D scene: %s\n", error.what());
        return 1;
    }
}
