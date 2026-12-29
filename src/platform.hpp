#pragma once

#include <simplegl/simplegl.hpp>

namespace simplegl::platform {
void prepare_video();
bool set_vsync(bool requested);
Size framebuffer_size(SDL_Window* window);
unsigned worker_count();
}
