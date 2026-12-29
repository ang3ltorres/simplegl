#include "../platform.hpp"
#include <simplegl/application.hpp>

#include <SDL3/SDL.h>
#include <emscripten/emscripten.h>

#include <cstdio>
#include <stdexcept>

namespace {
struct BrowserLoop {
    std::unique_ptr<simplegl::Application> app;
    bool idle{};
};

void next_frame(void* state) {
    auto* loop = static_cast<BrowserLoop*>(state);
    if (loop->idle) {
        SDL_PumpEvents();
        if (!SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST)) return;
    }
    try {
        const auto next = loop->app->frame();
        loop->idle = next == simplegl::NextFrame::on_event;
        if (next != simplegl::NextFrame::quit) return;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "simplegl: %s\n", error.what());
    }
    emscripten_cancel_main_loop();
    delete loop;
}
}

void simplegl::run(std::unique_ptr<Application> application) {
    emscripten_set_main_loop_arg(next_frame, new BrowserLoop{std::move(application)}, 0, false);
}

namespace simplegl::platform {
void prepare_video() {
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_CANVAS_SELECTOR, "#canvas");
}

// requestAnimationFrame already paces the application to the display.
bool set_vsync(bool) { return true; }

Size framebuffer_size(SDL_Window* window) {
    Size pixels{};
    if (!SDL_GetWindowSizeInPixels(window, &pixels.width, &pixels.height))
        throw std::runtime_error(SDL_GetError());
    return pixels;
}

// Browser builds use Jolt's serial queue and require no shared memory.
unsigned worker_count() { return 0; }
}
