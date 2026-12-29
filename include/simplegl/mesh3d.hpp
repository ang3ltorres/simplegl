#pragma once

#include <simplegl/simplegl.hpp>
#include <simplegl/math3d.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace simplegl {

struct Vertex3D {
    Vec3 position;
    Color color{}; // Alpha is used by cutout materials.
};
static_assert(sizeof(Vertex3D) == 16);

struct Bounds3D { Vec3 min; Vec3 max; };

// Values match the glTF sampler enums.
enum class MeshWrap : int { repeat = 10497, clamp = 33071, mirror = 33648 };
enum class MeshFilter : int {
    nearest = 9728, linear = 9729, nearest_mipmap_nearest = 9984,
    linear_mipmap_nearest = 9985, nearest_mipmap_linear = 9986, linear_mipmap_linear = 9987
};

struct MeshTexture {
    std::vector<std::byte> image; // Encoded image, decoded when the mesh is uploaded.
    MeshWrap wrap_s{MeshWrap::repeat};
    MeshWrap wrap_t{MeshWrap::repeat};
    MeshFilter min_filter{MeshFilter::linear_mipmap_linear};
    MeshFilter mag_filter{MeshFilter::linear};
    // Optional in-place transform of tightly packed RGBA8 before upload and mip generation.
    void (*process_rgba)(std::span<unsigned char> pixels){};
    bool operator==(const MeshTexture&) const = default;
};

struct MeshDrawRange {
    std::size_t first_index{};
    std::size_t index_count{};
    std::optional<std::size_t> texture;
    float alpha_cutoff{-1}; // A negative value disables the cutout test.
    bool alpha_blend{};     // Composite in submission order without writing depth.
};

struct SkinVertex {
    std::array<std::uint8_t, 4> joints;
    std::array<float, 4> weights;
};

struct MeshData {
    std::vector<Vertex3D> vertices;
    std::vector<std::uint32_t> indices; // Triangles, three indices per face.
    Bounds3D bounds{};
    std::vector<Vec3> normals{}; // Optional, one per vertex for lit drawing.
    std::vector<Vec2> texture_coordinates{};
    std::vector<MeshTexture> textures{};
    std::vector<MeshDrawRange> draw_ranges{};
    std::vector<SkinVertex> skin{};
};

// Freeze a skinned mesh before upload. Uses the lit shader's blend for
// positions and normals, updates the bounds and discards the skin weights.
// An invalid pose or skin throws std::invalid_argument without changing the mesh.
void bake_pose(MeshData& mesh, std::span<const Mat4> palette);

struct GltfOptions {
    bool load_normals{false}; // Load authored normals or generate flat face normals.
    bool load_textures{false}; // Base-color textures and opaque, cutout or blended materials.
    std::string_view root_node{}; // Empty loads all roots. Otherwise select a named root of the default scene.
};

// Load a glTF 2.0 scene from .gltf or .glb. Bake node transforms and the default
// skin pose into static triangles with base-color factors and optional COLOR_0.
// When requested, normals are baked into the same space as the positions.
// File and import errors throw std::runtime_error.
[[nodiscard]] MeshData load_gltf(const char* path, const GltfOptions& options = {});

struct GltfRootMesh {
    MeshData mesh;
    Mat4 transform;
};

// Select a named scene root via options.root_node. The mesh uses that root's local
// coordinates, and transform places it back in the authored scene.
[[nodiscard]] GltfRootMesh load_gltf_root(const char* path, const GltfOptions& options);

// Phong reflection evaluated at vertices and interpolated across triangles.
// Direction and camera are in world space. Direction points toward the light.
struct PhongLighting {
    Vec3 toward_light{0.5f, 1.0f, 1.0f};
    Color light_color{};
    float ambient{0.25f};
    float diffuse{0.85f};
    float specular{0.55f};
    float shininess{16.0f};
    bool operator==(const PhongLighting&) const = default;
};

// Project a mask8 texture onto world XZ. The first row is at area.y (Z).
// Coverage mixes the overlay color into the lit surface without changing
// depth or opacity. The texture must be alive for the duration of draw_lit.
struct PlanarOverlay {
    const Texture& mask;
    Rect area;
    Color color;
    // Optional world XZ bounds for rigid surfaces. Whole draw ranges
    // outside may be skipped. Include any geometry needed for depth.
    std::optional<Rect> draw_bounds{};
};

// Blend lit surfaces into a solid color by radial distance from the eye.
struct DistanceFog {
    Color color{};
    float start_distance{};
    float end_distance{};
    bool operator==(const DistanceFog&) const = default;
};

namespace detail { struct Mesh3DState; struct Renderer3DState; struct MeshTextureCache; }

// Lit meshes can use an existing alpha channel as a tint weight.
// Zero preserves the original color and one applies the full draw tint.
enum class TintMask { none, vertex_alpha, texture_alpha };

struct UnlitInstance {
    Mat4 mvp;
    Color tint{};
};

struct LitInstance {
    Mat4 model;
    Color tint{};
    Vec2 texture_offset{};
    float dissolve{}; // Same ordered coverage as draw_lit, independent per copy.
};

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
    // The selected channel no longer contributes to cutouts in draw_lit.
    // Unlit draws and other meshes sharing the textures are unaffected.
    void set_tint_mask(TintMask mask);

private:
    friend class Renderer3D;
    explicit Mesh3D(std::unique_ptr<detail::Mesh3DState> state) noexcept;
    std::unique_ptr<detail::Mesh3DState> state_;
};

// Keep this handle alive while loading related models on the main thread.
// The last handle releases the encoded keys. Meshes retain their GPU images.
class MeshTextureBatch final {
public:
    [[nodiscard]] std::size_t uploads() const noexcept;
    [[nodiscard]] std::size_t reused() const noexcept;
    [[nodiscard]] std::size_t bytes_saved() const noexcept; // RGBA8 base levels, excluding mipmaps.
private:
    friend class Renderer3D;
    explicit MeshTextureBatch(std::shared_ptr<detail::MeshTextureCache> cache);
    std::shared_ptr<detail::MeshTextureCache> cache_;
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

    // Within a batch, create_mesh shares identical encoded images with the
    // same sampler and process_rgba function. The function must be deterministic.
    // Nested batches on this renderer share a cache. No cache is kept by default.
    [[nodiscard]] MeshTextureBatch cache_textures();

    // Related geometry can reuse an existing mesh's texture slots. In that
    // case leave data.textures empty. Both meshes own the shared images.
    [[nodiscard]] Mesh3D create_mesh(const MeshData& data, const Mesh3D* texture_source = nullptr);
    // Blended draws depth-test against opaque geometry without writing depth.
    // Submit them after opaque surfaces, alpha draws in back-to-front order.
    void draw(const Mesh3D& mesh, const Mat4& model_view_projection, Color tint = {},
              bool cull_back_faces = false, Blend blend = Blend::opaque);
    // Copies retain submission order, including back-to-front alpha effects.
    void draw_instances(const Mesh3D& mesh, std::span<const UnlitInstance> instances,
                        bool cull_back_faces = false, Blend blend = Blend::opaque);
    // Requires normals, an invertible affine model and affine skin matrices.
    // texture_offset scrolls normalized UVs without changing the mesh.
    // Ordered screen-door fade from solid (0) to fully dissolved (1).
    void draw_lit(const Mesh3D& mesh, const Mat4& model, const Mat4& view_projection,
                  Vec3 eye, const PhongLighting& light = {}, Color tint = {},
                  bool cull_back_faces = false, const std::optional<DistanceFog>& fog = std::nullopt,
                  std::span<const Mat4> palette = {}, float dissolve = 0, Vec2 texture_offset = {},
                  const PlanarOverlay* overlay = nullptr);

    // Opaque copies of one mesh. Skinned copies take one equally sized
    // palette per instance, concatenated in instance order. Keep coplanar
    // geometry that needs strict material ordering in separate draw_lit calls.
    void draw_lit_instances(const Mesh3D& mesh, std::span<const LitInstance> instances,
                            const Mat4& view_projection, Vec3 eye, const PhongLighting& light = {},
                            bool cull_back_faces = false, const std::optional<DistanceFog>& fog = std::nullopt,
                            std::span<const Mat4> palettes = {});

private:
    std::unique_ptr<detail::Renderer3DState> state_;
};

inline constexpr std::size_t max_skin_joints = 48;

struct AnimationClip {
    std::string name;
    float duration{};
    std::size_t joint_count{};
    std::vector<Mat4> frames; // Contiguous skin matrices, frame-major.
    // Loop a repeating motion, or hold the first and last poses of a one-shot.
    void sample(float seconds, std::span<Mat4> palette) const;
    void sample_clamped(float seconds, std::span<Mat4> palette) const;
};

struct AnimatedMesh {
    Mesh3D mesh;
    std::vector<std::string> joints;
    std::vector<AnimationClip> clips;
};

struct AnimatedMeshData {
    MeshData mesh;
    std::vector<std::string> joints;
    std::vector<AnimationClip> clips;
    // Mesh space to each joint's local bind space, in palette order.
    std::vector<Mat4> inverse_bind;
};

// One skin with synchronized, evenly spaced LINEAR translation, rotation and scale keys.
// Precompute the joint matrices once. Instances only interpolate and upload a palette.
// Use the CPU overload to customize textures or geometry before the first upload.
// A selected scene root must contain the complete rig, including its joints.
[[nodiscard]] AnimatedMeshData load_animated_gltf(const char* path, bool load_textures = false,
                                                  std::string_view root_node = {});

// Optionally return the bind mesh for deriving alternate geometry without parsing twice.
// Normals are always loaded. Enable load_textures to retain material batches and UVs.
[[nodiscard]] AnimatedMesh load_animated_gltf(Renderer3D& renderer, const char* path,
                                              MeshData* bind_mesh = nullptr, bool load_textures = false);

} // namespace simplegl
