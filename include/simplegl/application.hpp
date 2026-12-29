#pragma once

#include <memory>

namespace simplegl {

// Return on_event for an idle menu or paused screen. The next event stays
// queued until frame() consumes it through the usual renderer.poll_event().
// Use poll for network lobbies waiting on input outside SDL.
enum class NextFrame { animate, poll, on_event, quit };

struct Application {
    virtual ~Application() = default;
    virtual NextFrame frame() = 0;
};

// Own the application until quit. On Linux this runs the loop on the calling
// thread. In a browser it schedules frames and returns to JavaScript.
void run(std::unique_ptr<Application> application);

} // namespace simplegl
