#include "../platform.hpp"
#include <simplegl/application.hpp>

#include <SDL3/SDL.h>
#include <EGL/egl.h>

#include <algorithm>
#include <stdexcept>
#include <thread>

void simplegl::run(std::unique_ptr<Application> application) {
    const bool android = SDL_strcmp(SDL_GetPlatform(), "Android") == 0;
    for (;;) {
        switch (application->frame()) {
        case NextFrame::quit: return;
        case NextFrame::on_event: {
            // Android wakes its lifecycle queue on every SDL_PushEvent, including
            // the poll sentinel SDL creates while waiting. Disable it only during
            // the blocking wait so an idle menu cannot keep waking itself up.
            const bool sentinel = android && SDL_EventEnabled(SDL_EVENT_POLL_SENTINEL);
            if (sentinel) SDL_SetEventEnabled(SDL_EVENT_POLL_SENTINEL, false);
            if (!SDL_WaitEvent(nullptr)) SDL_Delay(16);
            if (sentinel) SDL_SetEventEnabled(SDL_EVENT_POLL_SENTINEL, true);
            break;
        }
        case NextFrame::poll: SDL_Delay(10); break;
        case NextFrame::animate: break;
        }
    }
}

namespace simplegl::platform {
void prepare_video() {
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
}

bool set_vsync(bool requested) {
    SDL_GL_SetSwapInterval(requested ? 1 : 0);
    int interval = 0;
    return SDL_GL_GetSwapInterval(&interval) && interval != 0;
}

Size framebuffer_size(SDL_Window*) {
    // Hidden Wayland windows can report a requested size before the
    // native EGL drawable is resized. Query the actual rendering surface.
    // The renderer has made its context current. Query EGL directly because
    // SDL's Android driver does not implement the window-surface lookup.
    const EGLDisplay display = eglGetCurrentDisplay();
    const EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    EGLint width = 0;
    EGLint height = 0;
    if (!display || !surface || !eglQuerySurface(display, surface, EGL_WIDTH, &width) ||
        !eglQuerySurface(display, surface, EGL_HEIGHT, &height) || width <= 0 || height <= 0) {
        throw std::runtime_error("querying EGL framebuffer dimensions failed");
    }
    return {width, height};
}

unsigned worker_count() {
    static const unsigned cores = std::thread::hardware_concurrency();
    return cores < 3 ? 0 : std::min(3u, cores - 2);
}
}
