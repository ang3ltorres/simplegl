#pragma once

#include <simplegl/simplegl.hpp>

// Private bridge for built-in rendering modules. Raw GL/context access remains
// outside the public API; the core owns frame ordering and context lifetime.
namespace simplegl::detail {
struct RenderAccess {
    static std::shared_ptr<Device> device(Renderer& renderer);
    static void make_current(const std::shared_ptr<Device>& device);
    static bool make_current_noexcept(const std::shared_ptr<Device>& device) noexcept;
    static void prepare_3d(const std::shared_ptr<Device>& device, bool visible, bool cull, bool mirrored, Blend blend);
    static void use_mesh_program(const std::shared_ptr<Device>& device, unsigned int program);
    static void set_mesh_blend(const std::shared_ptr<Device>& device, Blend blend);
    static void record_triangles(const std::shared_ptr<Device>& device, std::size_t count) noexcept;
    static unsigned int compile_program(const char* vertex, const char* fragment);
};
}
