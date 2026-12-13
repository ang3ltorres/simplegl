#include <simplegl/simplegl.hpp>

#include <SDL3/SDL.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    try {
        bool hidden = false;
        int frames = 0;
        const char* image_path = nullptr;
        const char* screenshot = nullptr;
        for (int i = 1; i < argc; ++i) {
            const std::string_view argument(argv[i]);
            if (argument == "--hidden") hidden = true;
            else if (argument == "--frames" && i + 1 < argc) {
                frames = std::atoi(argv[++i]);
                if (frames <= 0) return 2;
            } else if (argument == "--image" && i + 1 < argc) image_path = argv[++i];
            else if (argument == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
            else {
                std::fprintf(stderr, "usage: simplegl_render_texture [--image FILE] [--hidden] [--frames N] [--screenshot FILE.bmp]\n");
                return 2;
            }
        }
        using namespace simplegl;
        Renderer renderer({.title = "simplegl | render textures + sprites | Escape to close",
                           .size = {960, 600}, .hidden = hidden});
        std::array<Color, 8 * 8> pixels;
        for (std::size_t i = 0; i < pixels.size(); ++i) {
            pixels[i] = ((i % 8) / 2 + (i / 8) / 2) % 2 == 0 ? Color{255, 255, 255, 255} : Color{90, 135, 190, 255};
        }
        // Raw decoded RGBA8 and files yield the same Texture type.
        const auto checker = renderer.create_texture({8, 8}, pixels);
        Texture file_image;
        if (image_path) file_image = renderer.load_texture(image_path);
        Sprite tile(image_path ? file_image : checker);
        tile.position = {80, 53};
        tile.origin = {0.5f, 0.5f};
        const Size image_size = tile.texture()->size();
        tile.scale = {64.0f / static_cast<float>(image_size.width), 64.0f / static_cast<float>(image_size.height)};

        auto canvas = renderer.create_render_texture({320, 180});
        Sprite panel(canvas.texture());
        panel.position = {80, 75};
        panel.scale = {2.5f, 2.5f};
        Sprite thumbnail(canvas.texture()); // Same GPU image, independent transform/tint.
        thumbnail.position = {675, 420};
        thumbnail.scale = {0.7f, 0.7f};
        thumbnail.origin = {0.5f, 0.5f};
        thumbnail.rotation = -0.13f;
        thumbnail.tint = {150, 220, 255, 210};

        bool running = true;
        for (int frame = 0; running && (frames == 0 || frame < frames); ++frame) {
            SDL_Event event;
            while (renderer.poll_event(event)) {
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
                    (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_ESCAPE)) running = false;
            }
            if (!running) break;
            const float time = static_cast<float>(frame) / 60.0f;
            renderer.begin(canvas); // Transparent clear; nothing is copied through CPU memory.
            renderer.fill_rect({0, 0, 320, 180}, {26, 40, 65, 230});
            for (int y = 0; y < 5; ++y) {
                for (int x = 0; x < 9; ++x) {
                    renderer.fill_rect({12.0f + static_cast<float>(x) * 35, 12.0f + static_cast<float>(y) * 34, 2, 2},
                                       {90, 140, 180, 180});
                }
            }
            renderer.fill_rect({32, 40, 120, 85}, {245, 85, 110, 165});
            renderer.fill_rect({140, 60, 130, 85}, {40, 215, 180, 165});
            tile.rotation = time;
            tile.tint = {255, 225, 130, 210};
            renderer.draw(tile);
            Sprite second = tile;
            second.position = {197, 85};
            second.scale.x *= -0.75f;
            second.rotation = -time;
            second.tint = {120, 220, 255, 190};
            renderer.draw(second);
            renderer.end(); // Flush offscreen work, with no window swap.

            renderer.begin({12, 18, 31, 255});
            renderer.set_view({0, 0, 960, 600});
            renderer.fill_rect({70, 65, 820, 470}, {55, 75, 105, 255});
            renderer.draw(panel);
            renderer.draw(thumbnail);
            if (screenshot) {
                const Size size = renderer.target_size();
                std::vector<Color> image(static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height));
                renderer.read_pixels(image);
                SDL_Surface* surface = SDL_CreateSurfaceFrom(size.width, size.height, SDL_PIXELFORMAT_RGBA32,
                                                             image.data(), size.width * 4);
                if (!surface) throw std::runtime_error(SDL_GetError());
                const bool saved = SDL_SaveBMP(surface, screenshot);
                SDL_DestroySurface(surface);
                if (!saved) throw std::runtime_error(SDL_GetError());
                running = false;
            }
            renderer.end();
            // Return to automatic target-sized views for next frame's canvas.
            renderer.reset_view();
            if (!renderer.vsync_enabled() && !hidden) SDL_Delay(16);
        }
        std::puts("Render texture / sprite demo completed.");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "simplegl: %s\n", error.what());
        return 1;
    }
}
