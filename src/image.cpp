#include <simplegl/simplegl.hpp>
#include "render_access.hpp"
#include "image_backend.h"

#include <GLES3/gl3.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace simplegl {
Texture Renderer::load_texture(const char* path, Filter filter) {
    if (!path || !*path || (filter != Filter::nearest && filter != Filter::linear)) {
        throw std::invalid_argument("image path and filter must be valid");
    }
    detail::RenderAccess::make_current(device_);
    GLint maximum = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximum);
    int width = 0;
    int height = 0;
    const auto decode_error = [path] {
        const char* reason = simplegl_image_failure();
        return std::runtime_error(std::string("loading image '") + path + "': " + (reason ? reason : "decode failed"));
    };
    // Reject oversized assets before allocating their full decoded image.
    if (!simplegl_image_info(path, &width, &height)) throw decode_error();
    if (width <= 0 || height <= 0 || width > maximum || height > maximum) {
        throw std::invalid_argument("image dimensions exceed GPU texture limits");
    }
    std::unique_ptr<unsigned char, decltype(&simplegl_image_free)> pixels(
        simplegl_image_load_rgba(path, &width, &height), simplegl_image_free);
    if (!pixels) throw decode_error();
    // Color consists of four byte channels; no format conversion/copy is needed.
    const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    return create_texture({width, height}, {reinterpret_cast<const Color*>(pixels.get()), count}, filter);
}
} // namespace simplegl
