#pragma once

#include <simplegl/simplegl.hpp>
#include <simplegl/math3d.hpp>

#include <memory>
#include <vector>

namespace simplegl {

struct Vertex3D {
    Vec3 position;
    Color color{}; // Opaque RGB; mesh drawing ignores alpha.
};
static_assert(sizeof(Vertex3D) == 16);

struct Bounds3D { Vec3 min; Vec3 max; };

struct MeshData {
    std::vector<Vertex3D> vertices;
    std::vector<std::uint32_t> indices; // Triangles, three indices per face.
    Bounds3D bounds{};
    std::vector<Vec3> normals{}; // Optional, one per vertex for lit drawing.
};

struct GltfOptions {
    bool load_normals{false}; // Load authored normals or generate flat face normals.
};

// Load a glTF 2.0 scene from .gltf or .glb. Bake node transforms and the default
// skin pose into static triangles with base-color factors and optional COLOR_0.
// When requested, normals are baked into the same space as the positions.
// File and import errors throw std::runtime_error.
[[nodiscard]] MeshData load_gltf(const char* path, const GltfOptions& options = {});

// Phong reflection evaluated at vertices and interpolated across triangles.
// Direction and camera are in world space. Direction points toward the light.
struct PhongLighting {
    Vec3 toward_light{0.5f, 1.0f, 1.0f};
    Color light_color{};
    float ambient{0.25f};
    float diffuse{0.85f};
    float specular{0.55f};
    float shininess{16.0f};
};

namespace detail { struct Mesh3DState; struct Renderer3DState; }

class Mesh3D final {
public:
    Mesh3D() noexcept;
    ~Mesh3D();
    Mesh3D(const Mesh3D&) = delete;
    Mesh3D& operator=(const Mesh3D&) = delete;
    Mesh3D(Mesh3D&&) noexcept;
    Mesh3D& operator=(Mesh3D&&) noexcept;
    [[nodiscard]] explicit operator bool() const noexcept;
    [[nodiscard]] std::size_t triangle_count() const noexcept;
    [[nodiscard]] std::size_t gpu_bytes() const noexcept;

private:
    friend class Renderer3D;
    explicit Mesh3D(std::unique_ptr<detail::Mesh3DState> state) noexcept;
    std::unique_ptr<detail::Mesh3DState> state_;
};

// Uses an existing Renderer context. Drawing requires depth_buffer=true on the
// active window or render texture. Geometry is
// uploaded once and retained only on the GPU. All use/destruction is main-thread.
// Draw inside Renderer::begin/end; 2D and 3D calls preserve submission order.
class Renderer3D final {
public:
    explicit Renderer3D(Renderer& renderer);
    ~Renderer3D();
    Renderer3D(const Renderer3D&) = delete;
    Renderer3D& operator=(const Renderer3D&) = delete;
    Renderer3D(Renderer3D&&) = delete;
    Renderer3D& operator=(Renderer3D&&) = delete;

    [[nodiscard]] Mesh3D create_mesh(const MeshData& data);
    void draw(const Mesh3D& mesh, const Mat4& model_view_projection, Color tint = {},
              bool cull_back_faces = false);
    // Requires uploaded normals and an invertible affine model transform.
    void draw_lit(const Mesh3D& mesh, const Mat4& model, const Mat4& view_projection,
                  Vec3 eye, const PhongLighting& light = {}, Color tint = {},
                  bool cull_back_faces = false);

private:
    void prepare_draw(const Mesh3D& mesh, const Mat4& mvp, bool cull_back_faces, bool mirrored);
    void submit_draw(const Mesh3D& mesh);
    std::unique_ptr<detail::Renderer3DState> state_;
};

} // namespace simplegl
