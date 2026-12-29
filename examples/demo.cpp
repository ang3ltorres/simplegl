#include <simplegl/application.hpp>
#include <simplegl/simplegl.hpp>

#include <SDL3/SDL_timer.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <numbers>
#include <string_view>

struct Demo final : simplegl::Application {
    simplegl::Renderer renderer;
    simplegl::Texture texture;
    int remaining;
    Uint64 start;

    Demo(bool hidden, int frames)
        : renderer({.title = "simplegl | OpenGL ES 3 | Escape to close", .hidden = hidden}),
          remaining(frames), start(SDL_GetTicksNS()) {
        std::printf("%s\n%s\n", renderer.graphics_version(), renderer.gpu_name());

        // A small procedural atlas keeps this example independent of image codecs.
        constexpr int atlas_size = 32;
        std::array<simplegl::Color, atlas_size * atlas_size> pixels{};
        for (int y = 0; y < atlas_size; ++y) {
            for (int x = 0; x < atlas_size; ++x) {
                const bool checker = ((x / 4) + (y / 4)) % 2 == 0;
                pixels[static_cast<std::size_t>(y * atlas_size + x)] =
                    checker ? simplegl::Color{65, 190, 230, 255} : simplegl::Color{18, 75, 115, 255};
            }
        }
        texture = renderer.create_texture({atlas_size, atlas_size}, pixels);
    }

    simplegl::NextFrame frame() override {
        SDL_Event event;
        while (renderer.poll_event(event)) {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
                (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_ESCAPE)) {
                return simplegl::NextFrame::quit;
            }
        }
        const float time = static_cast<float>(static_cast<double>(SDL_GetTicksNS() - start) * 1e-9);
        renderer.begin({13, 19, 30, 255});
        // A fixed world view automatically scales with the window's framebuffer.
        renderer.set_view({0, 0, 960, 540});
        renderer.fill_rect({32, 32, 896, 476}, {24, 37, 55, 255});
        for (int y = 0; y < 7; ++y) {
            for (int x = 0; x < 15; ++x) {
                const float phase = time + static_cast<float>(x + y) * 0.16f;
                renderer.draw(texture,
                    {58.0f + static_cast<float>(x) * 57.0f,
                     58.0f + static_cast<float>(y) * 60.0f + std::sin(phase) * 8.0f, 38, 38},
                    {.rotation = std::sin(phase) * std::numbers::pi_v<float> * 0.15f,
                     .origin = {0.5f, 0.5f}});
            }
        }
        // These translucent rectangles intentionally overlap in submission order.
        renderer.fill_rect({365, 210, 150, 120}, {240, 90, 70, 155});
        renderer.fill_rect({435, 255, 150, 120}, {75, 210, 140, 155});
        renderer.end();
        if (remaining && !--remaining) return simplegl::NextFrame::quit;
        if (!renderer.vsync_enabled()) SDL_Delay(16);
        return simplegl::NextFrame::animate;
    }

    ~Demo() override {
        const auto& stats = renderer.stats();
        std::printf("last frame: %llu rendered, %llu draw calls, %llu upload bytes\n",
                    static_cast<unsigned long long>(stats.rendered),
                    static_cast<unsigned long long>(stats.draw_calls),
                    static_cast<unsigned long long>(stats.uploaded_bytes));
    }
};

int main(int argc, char** argv) {
    try {
        // --frames N makes the example useful for automated smoke runs as well.
        int frame_limit = 0;
        bool hidden = false;
        for (int argument = 1; argument < argc; ++argument) {
            if (std::string_view(argv[argument]) == "--hidden") hidden = true;
            else if (std::string_view(argv[argument]) == "--frames" && argument + 1 < argc) {
                frame_limit = std::atoi(argv[++argument]);
                if (frame_limit <= 0) return 2;
            } else {
                std::fprintf(stderr, "usage: simplegl_demo [--hidden] [--frames N]\n");
                return 2;
            }
        }

        simplegl::run(std::make_unique<Demo>(hidden, frame_limit));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "simplegl: %s\n", error.what());
        return 1;
    }
}
