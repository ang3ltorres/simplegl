#include <simplegl/mesh3d.hpp>
#include "image_backend.h"
#include "normal3d.hpp"
#include "render_access.hpp"

#include <GLES3/gl3.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace simplegl {
namespace {
constexpr std::size_t unlit_vectors = 240;
constexpr const char* vertex_shader = R"glsl(#version 300 es
precision highp float;
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
#ifdef INSTANCED
uniform vec4 poses[240];
flat out highp vec4 tint;
#else
uniform mat4 mvp;
uniform vec4 tint;
#endif
layout(location = 3) in vec2 texcoord;
out highp vec2 uv;
out highp vec3 eye_offset;
out mediump float opacity;
out mediump vec3 vertex_color;
void main() {
#ifdef INSTANCED
    int base = 5 * gl_InstanceID;
    mat4 mvp = mat4(poses[base], poses[base+1], poses[base+2], poses[base+3]);
    tint = poses[base+4];
#endif
    uv = texcoord;
    eye_offset = vec3(0.0);
    opacity = color.a;
    gl_Position = mvp * vec4(position, 1.0);
    vertex_color = color.rgb * tint.rgb;
}
)glsl";
constexpr const char* lit_vertex_shader = R"glsl(#version 300 es
precision highp float;
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec3 normal;
#ifdef SKINNED
layout(location = 4) in uvec4 joints;
layout(location = 5) in vec4 weights;
uniform int influences;
#ifndef INSTANCED
uniform mat4 bones[48];
#endif
#endif
#ifdef INSTANCED
uniform vec4 poses[POSE_VECTORS];
uniform int stride;
flat out highp vec4 tint;
flat out mediump float dissolve;
// Three columns store the basis. The three unused W components carry
// translation, so a bone needs only three vertex uniform vectors.
mat4 affine_at(int index) {
    vec4 x = poses[index], y = poses[index+1], z = poses[index+2];
    return mat4(vec4(x.xyz, 0.0), vec4(y.xyz, 0.0), vec4(z.xyz, 0.0), vec4(x.w, y.w, z.w, 1.0));
}
#else
uniform mat4 mvp;
uniform mat4 model;
uniform mat3 normal_transform;
uniform vec2 texture_offset;
uniform highp vec4 tint; // RGB multiplier and lit tint mask selection.
#endif
uniform vec3 eye;
uniform vec3 toward_light;
uniform vec3 light_color;
uniform vec4 phong; // Ambient, diffuse, specular, shininess.
layout(location = 3) in vec2 texcoord;
out highp vec2 uv;
out highp vec3 eye_offset;
out mediump float opacity;
out mediump vec3 vertex_color;
void main() {
#ifdef INSTANCED
    int base = gl_InstanceID * stride;
    mat4 mvp = mat4(poses[base], poses[base+1], poses[base+2], poses[base+3]);
    mat4 model = affine_at(base+4);
    vec4 nx = poses[base+7], ny = poses[base+8], nz = poses[base+9];
    mat3 normal_transform = mat3(nx.xyz, ny.xyz, nz.xyz);
    vec2 texture_offset = vec2(nx.w, ny.w);
    dissolve = nz.w;
    tint = poses[base+10];
#endif
    uv = texcoord + texture_offset;
    opacity = tint.w == 1.0 ? 1.0 : color.a;
    vec4 p = vec4(position, 1.0);
    vec3 n = normal;
#ifdef SKINNED
#ifdef INSTANCED
#define BONE(i) affine_at(base + 11 + 3 * int(i))
#else
#define BONE(i) bones[i]
#endif
    mat4 skin = BONE(joints.x);
    if (influences > 1)
        skin = weights.x * skin + weights.y * BONE(joints.y);
    if (influences > 2)
        skin = skin + weights.z * BONE(joints.z) + weights.w * BONE(joints.w);
    p = skin * p;
    n = mat3(skin) * n;
#endif
    gl_Position = mvp * p;
    vec3 world = (model * p).xyz;
    n = normalize(normal_transform * n);
    vec3 to_eye = eye - world;
    eye_offset = to_eye;
    vec3 view = to_eye * inversesqrt(max(dot(to_eye, to_eye), 1e-16));
    float facing = dot(n, toward_light);
    float diffuse = max(facing, 0.0);
    float specular = 0.0;
    if (facing > 0.0) {
        vec3 reflected = reflect(-toward_light, n);
        specular = pow(max(dot(reflected, view), 0.0), phong.w);
    }
    float weight = tint.w == 1.0 ? color.a : (tint.w == 2.0 ? 0.0 : 1.0);
    vec3 albedo = color.rgb * mix(vec3(1.0), tint.rgb, weight);
    // Interpolate the final lit RGB, including the plastic specular highlight.
    vertex_color = min(albedo * (phong.x + light_color * (phong.y * diffuse)) +
                       light_color * (phong.z * specular), vec3(1.0));
}
)glsl";
constexpr const char* fragment_shader = R"glsl(#version 300 es
precision mediump float;
in mediump vec3 vertex_color;
in mediump float opacity;
in highp vec2 uv;
in highp vec3 eye_offset;
#ifdef INSTANCED
flat in highp vec4 tint;
#else
uniform highp vec4 tint;
#endif
#ifdef PLANAR_OVERLAY
uniform sampler2D overlay_image;
uniform highp vec4 overlay_uv;
uniform vec4 overlay_color;
#endif
uniform sampler2D base_image;
uniform bool textured;
uniform vec2 material_alpha; // Cutoff and whether this range uses straight alpha.
#ifndef UNLIT
#ifdef INSTANCED
flat in mediump float dissolve;
#else
uniform float dissolve;
#endif
uniform highp vec2 fog_range;
uniform vec3 fog_color;
#endif
out vec4 output_color;
void main() {
#ifndef UNLIT
    // Keep the coverage lookup out of unlit particle bursts.
    if (dissolve > 0.0) {
        // Ordered coverage preserves depth writes without a sorted transparent pass.
        // Interleave the two low bits to produce a 4x4 Bayer pattern.
        // Some GLES drivers miscompile dynamically indexed local arrays.
        ivec2 cell = ivec2(gl_FragCoord.xy) & 3;
        int column = cell.x ^ cell.y;
        int rank = (column & 1) * 8 + (cell.y & 1) * 4 + (column & 2) + (cell.y >> 1);
        if (float(rank)+0.5 < dissolve*16.0) discard;
    }
#endif
    vec4 texel = textured ? texture(base_image, uv) : vec4(1.0);
#ifndef UNLIT
    if (tint.w == 2.0) {
        texel.rgb *= mix(vec3(1.0), tint.rgb, texel.a);
        texel.a = 1.0;
    }
#endif
    float coverage = texel.a * opacity;
    if (material_alpha.x >= 0.0 && coverage < material_alpha.x) discard;
    vec3 color = vertex_color * texel.rgb;
    float alpha = material_alpha.y > 0.0 ? coverage : 1.0;
#ifdef UNLIT
    if (tint.a >= 0.0) alpha = tint.a * coverage;
#else
    if (fog_range.y > 0.0) {
        highp float fog = smoothstep(fog_range.x, fog_range.y, length(eye_offset));
        color = mix(color, fog_color, fog);
    }
#endif
#ifdef PLANAR_OVERLAY
    highp vec2 projected = overlay_uv.xy - eye_offset.xz * overlay_uv.zw;
    color = mix(color, overlay_color.rgb, overlay_color.a * texture(overlay_image, projected).r);
#endif
    output_color = vec4(color, alpha);
}
)glsl";

constexpr float channel = 1.0f / 255;
void upload_color(GLint uniform, Color color) {
    glUniform3f(uniform, color.r * channel, color.g * channel, color.b * channel);
}

void check_gl(const char* operation) {
    if (const auto error = glGetError(); error != GL_NO_ERROR) {
        throw std::runtime_error(std::string(operation) + ": GL error " + std::to_string(error));
    }
}
std::size_t upload_texture(GLuint& id, const MeshTexture& texture, GLint maximum) {
    if (texture.image.empty() || texture.image.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::invalid_argument("invalid encoded mesh texture size");
    }
    const auto size = static_cast<int>(texture.image.size());
    int width = 0, height = 0;
    if (!simplegl_image_info_memory(texture.image.data(), size, &width, &height) ||
        width <= 0 || height <= 0 || width > maximum || height > maximum) {
        throw std::runtime_error("invalid mesh texture dimensions or image format");
    }
    const std::unique_ptr<unsigned char, decltype(&simplegl_image_free)> pixels(
        simplegl_image_load_rgba_memory(texture.image.data(), size, &width, &height), simplegl_image_free);
    if (!pixels) throw std::runtime_error("could not decode mesh texture");
    if (texture.process_rgba) {
        texture.process_rgba({pixels.get(), static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4});
    }
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.get());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(texture.wrap_s));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<GLint>(texture.wrap_t));
    const auto min_filter = static_cast<GLint>(texture.min_filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(texture.mag_filter));
    if (min_filter >= GL_NEAREST_MIPMAP_NEAREST) glGenerateMipmap(GL_TEXTURE_2D);
    check_gl("uploading mesh texture");
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
}

// Extract the six GLES clip planes in mesh space. A range can be skipped
// only when its entire box lies outside the same plane.
struct Frustum {
    struct Plane { Vec3 normal; float offset; };
    std::array<Plane, 6> planes;
    float tolerance{};

    explicit Frustum(const Mat4& mvp) {
        const auto& m = mvp.values;
        float largest = 0;
        for (const float value : m) {
            if (!std::isfinite(value)) throw std::invalid_argument("model/view/projection matrix must be finite");
            largest = std::max(largest, std::abs(value));
        }
        // Allow for rounding in both the GPU matrix product and plane extraction.
        tolerance = largest * (32 * std::numeric_limits<float>::epsilon());
        const Vec3 w{m[3], m[7], m[11]};
        for (std::size_t i = 0; i < 3; ++i) {
            const Vec3 row{m[i], m[i + 4], m[i + 8]};
            planes[2 * i] = {w + row, m[15] + m[i + 12]};
            planes[2 * i + 1] = {w - row, m[15] - m[i + 12]};
        }
    }

    struct Box {
        Vec3 center;
        Vec3 extent;
        float scale;
    };

    bool visible(const Box& box, std::span<const Mat4> palette) const noexcept {
        // A weighted vertex stays inside the union's convex hull. Reject a skinned
        // range only if one plane excludes every joint's transformed bind box.
        if (!palette.empty()) {
            for (const auto& [n, offset] : planes) {
                const bool inside = std::ranges::any_of(palette, [&](const Mat4& joint) {
                    const auto& m = joint.values;
                    const auto project = [&](std::size_t i) { return n.x*m[i] + n.y*m[i+1] + n.z*m[i+2]; };
                    const Vec3 local{project(0), project(4), project(8)};
                    const Vec3 extent{std::abs(local.x), std::abs(local.y), std::abs(local.z)};
                    return dot(local, box.center) + project(12) + offset + dot(extent, box.extent)
                        >= -tolerance * box.scale;
                });
                if (!inside) return false;
            }
            return true;
        }
        const float margin = tolerance * box.scale;
        for (const auto& [normal, offset] : planes) {
            const Vec3 absolute{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
            if (dot(normal, box.center) + offset + dot(absolute, box.extent) < -margin) return false;
        }
        return true;
    }
};

void check_weights(const SkinVertex& vertex) {
    float sum = 0;
    for (float weight : vertex.weights) {
        if (!(weight >= 0)) throw std::invalid_argument("invalid joint weight");
        sum += weight;
    }
    if (std::abs(sum - 1.0f) > 1e-4f) throw std::invalid_argument("skin weights must sum to one");
}

Frustum::Box range_bounds(const MeshData& data, std::span<const std::uint32_t> indices) {
    // Procedural meshes need not set MeshData::bounds. Use the actual indexed
    // positions so unused vertices cannot inflate a material's bounds.
    Vec3 low = data.vertices[indices.front()].position;
    Vec3 high = low;
    for (const auto index : indices) {
        const auto p = data.vertices[index].position;
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const float scale = std::max({1.0f, std::abs(low.x), std::abs(low.y), std::abs(low.z),
                                std::abs(high.x), std::abs(high.y), std::abs(high.z)});
    return {low * 0.5f + high * 0.5f, high * 0.5f - low * 0.5f, scale};
}
}

void bake_pose(MeshData& mesh, std::span<const Mat4> palette) {
    const auto count = mesh.vertices.size();
    if (!count || mesh.skin.size() != count || mesh.normals.size() != count)
        throw std::invalid_argument("skinning requires weights and normals for every vertex");
    for (const auto& joint : palette) {
        const auto& m = joint.values;
        if (m[3] != 0 || m[7] != 0 || m[11] != 0 || std::abs(m[15] - 1) > 1e-4f ||
            !std::ranges::all_of(m, [](float x) { return std::isfinite(x); }))
            throw std::invalid_argument("expected finite affine skin matrices");
    }
    // Only stage the two changing streams. Large texture and index buffers
    // stay in place even when the last vertex has an invalid influence.
    auto vertices = mesh.vertices;
    std::vector<Vec3> normals(count);
    Bounds3D box{};
    for (std::size_t i = 0; i < count; ++i) {
        const auto& skin = mesh.skin[i];
        check_weights(skin);
        Vec3 position{}, normal{};
        for (unsigned j = 0; j < 4; ++j) {
            if (skin.joints[j] >= palette.size()) throw std::invalid_argument("missing joint in skin palette");
            if (skin.weights[j] == 0) continue;
            const auto& m = palette[skin.joints[j]].values;
            const auto rotate = [&](Vec3 v) {
                return Vec3{m[0]*v.x + m[4]*v.y + m[8]*v.z,
                            m[1]*v.x + m[5]*v.y + m[9]*v.z,
                            m[2]*v.x + m[6]*v.y + m[10]*v.z};
            };
            position = position + (rotate(vertices[i].position) + Vec3{m[12], m[13], m[14]}) * skin.weights[j];
            normal = normal + rotate(mesh.normals[i]) * skin.weights[j];
        }
        normals[i] = detail::unit_normal(normal);
        if (!detail::finite(position) || normals[i] == Vec3{})
            throw std::invalid_argument("invalid skinned position or normal");
        vertices[i].position = position;
        if (i == 0) box = {position, position};
        box.min = {std::min(box.min.x, position.x), std::min(box.min.y, position.y), std::min(box.min.z, position.z)};
        box.max = {std::max(box.max.x, position.x), std::max(box.max.y, position.y), std::max(box.max.z, position.z)};
    }
    mesh.vertices = std::move(vertices);
    mesh.normals = std::move(normals);
    mesh.bounds = box;
    std::vector<SkinVertex>().swap(mesh.skin);
}

namespace detail {
struct Renderer3DState {
    // Uniforms survive other draws and program switches. Keep one snapshot
    // per linked shader, including the variants for skins and terrain.
    struct Lighting {
        Vec3 eye;
        PhongLighting light;
        std::optional<DistanceFog> fog;
        bool operator==(const Lighting&) const = default;
    };
    struct LitProgram {
        GLuint id{};
        GLint texture_offset{}, dissolve{}, mvp{}, model{}, normal{}, tint{}, eye{}, direction{}, color{}, phong{}, textured{}, cutoff{};
        GLint overlay_image{}, overlay_uv{}, overlay_color{};
        GLint fog_range{}, fog_color{}, bones{}, poses{}, stride{}, influences{};
        std::optional<Lighting> lighting;
        Vec2 last_offset{};
        float last_dissolve{};
    };
    std::shared_ptr<Device> device;
    GLuint program{};
    GLuint unlit_copies{};
    GLint unlit_poses{}, unlit_textured{}, unlit_cutoff{};
    GLint mvp_uniform{};
    GLint tint_uniform{}, textured_uniform{}, cutoff_uniform{};
    LitProgram regular, animated, copies, animated_copies, projected, animated_projected;
    GLint maximum_texture_size{};
    std::weak_ptr<MeshTextureCache> texture_cache;
    std::size_t pose_vectors{};
    std::unique_ptr<float[]> pose_stream;

    std::size_t batch_vectors(bool skinned) const {
        // Large palettes benefit from fewer uploads. Keep rigid batches
        // small so a driver needn't reserve a full skin buffer per draw.
        return skinned ? pose_vectors : std::min<std::size_t>(pose_vectors, 496);
    }

    void submit(const Mesh3DState* mesh, const Mat4& mvp, bool cull, bool mirrored,
                GLint textured_location, GLint cutoff_location, auto in_bounds, auto setup, std::span<const Mat4> palette = {},
                Blend blend = Blend::opaque);

    void init_unlit_copies() {
        std::string vertex(vertex_shader), fragment(fragment_shader);
        vertex.insert(vertex.find('\n') + 1, "#define INSTANCED\n");
        fragment.insert(fragment.find('\n') + 1, "#define INSTANCED\n#define UNLIT\n");
        unlit_copies = RenderAccess::compile_program(vertex.c_str(), fragment.c_str());
        unlit_poses = glGetUniformLocation(unlit_copies, "poses[0]");
        unlit_textured = glGetUniformLocation(unlit_copies, "textured");
        unlit_cutoff = glGetUniformLocation(unlit_copies, "material_alpha");
    }

    void init_lit(bool skinned, bool instanced = false, bool overlay = false) {
        auto& lit = overlay ? (skinned ? animated_projected : projected) :
                    instanced ? (skinned ? animated_copies : copies) : (skinned ? animated : regular);
        if (lit.id) return;
        static_assert(max_skin_joints == 48);
        std::string shader(lit_vertex_shader);
        if (skinned) shader.insert(shader.find('\n') + 1, "#define SKINNED\n");
        std::string fragment(fragment_shader);
        if (instanced) {
            shader.insert(shader.find('\n') + 1, "#define INSTANCED\n#define POSE_VECTORS " +
                          std::to_string(batch_vectors(skinned)) + "\n");
            fragment.insert(fragment.find('\n') + 1, "#define INSTANCED\n");
        }
        if (overlay) fragment.insert(fragment.find('\n') + 1, "#define PLANAR_OVERLAY\n");
        lit.id = RenderAccess::compile_program(shader.c_str(), fragment.c_str());
        if (overlay) {
            lit.overlay_image = glGetUniformLocation(lit.id, "overlay_image");
            lit.overlay_uv = glGetUniformLocation(lit.id, "overlay_uv");
            lit.overlay_color = glGetUniformLocation(lit.id, "overlay_color");
        }
        if (skinned) lit.influences = glGetUniformLocation(lit.id, "influences");
        if (instanced) {
            lit.poses = glGetUniformLocation(lit.id, "poses[0]");
            lit.stride = glGetUniformLocation(lit.id, "stride");
        } else if (skinned) lit.bones = glGetUniformLocation(lit.id, "bones[0]");
        lit.texture_offset = glGetUniformLocation(lit.id, "texture_offset");
        lit.dissolve = glGetUniformLocation(lit.id, "dissolve");
        lit.mvp = glGetUniformLocation(lit.id, "mvp");
        lit.model = glGetUniformLocation(lit.id, "model");
        lit.normal = glGetUniformLocation(lit.id, "normal_transform");
        lit.tint = glGetUniformLocation(lit.id, "tint");
        lit.eye = glGetUniformLocation(lit.id, "eye");
        lit.direction = glGetUniformLocation(lit.id, "toward_light");
        lit.color = glGetUniformLocation(lit.id, "light_color");
        lit.phong = glGetUniformLocation(lit.id, "phong");
        lit.textured = glGetUniformLocation(lit.id, "textured");
        lit.cutoff = glGetUniformLocation(lit.id, "material_alpha");
        lit.fog_range = glGetUniformLocation(lit.id, "fog_range");
        lit.fog_color = glGetUniformLocation(lit.id, "fog_color");
    }

    ~Renderer3DState() {
        if (device && RenderAccess::make_current_noexcept(device)) {
            // Some GLES translators reject a zero program name. Only variants
            // used by this scene were compiled.
            for (const GLuint id : {program, unlit_copies, projected.id, animated_projected.id,
                                    regular.id, animated.id, copies.id, animated_copies.id}) {
                if (id) glDeleteProgram(id);
            }
        }
    }
};
// Different models can use different slot numbers for the same image.
// Ranges store the raw GL name, so sharing adds no work to a draw.
struct MeshImage {
    std::shared_ptr<Device> device;
    GLuint id{};
    std::size_t bytes{};
    ~MeshImage() {
        if (id && RenderAccess::make_current_noexcept(device)) glDeleteTextures(1, &id);
    }
};
using TextureSet = std::vector<std::shared_ptr<MeshImage>>;

struct MeshTextureCache {
    struct Hash {
        std::size_t operator()(const MeshTexture& source) const noexcept {
            if (source.image.empty()) return 0;
            const auto* data = reinterpret_cast<const char*>(source.image.data());
            // The full key, including sampler and transform, is checked by equality.
            return std::hash<std::string_view>{}({data, source.image.size()});
        }
    };
    std::unordered_map<MeshTexture, std::shared_ptr<MeshImage>, Hash> images;
    std::size_t hits{}, saved{};
};

static std::shared_ptr<MeshImage> acquire_image(const Renderer3DState& renderer,
                                                const MeshTexture& source, MeshTextureCache* cache) {
    if (cache) {
        const auto found = cache->images.find(source);
        if (found != cache->images.end()) {
            ++cache->hits;
            cache->saved += found->second->bytes;
            return found->second;
        }
    }
    auto image = std::make_shared<MeshImage>();
    image->device = renderer.device;
    image->bytes = upload_texture(image->id, source, renderer.maximum_texture_size);
    // Publish only complete uploads. A rejected asset can be retried.
    if (cache) cache->images.emplace(source, image);
    return image;
}

struct Mesh3DState {
    struct DrawRange {
        std::uintptr_t index_offset;
        GLsizei index_count;
        GLuint texture;
        float alpha_cutoff;
        Frustum::Box bounds;
        bool alpha_blend{};
    };
    std::shared_ptr<Device> device;
    GLuint vao{};
    GLuint vertices{};
    GLuint indices{};
    GLuint normals{};
    GLuint skin{};
    GLint influences{};
    std::size_t required_joints{};
    GLuint uv{};
    TintMask tint_mask{};
    std::shared_ptr<TextureSet> textures;
    DrawRange single{};
    std::vector<DrawRange> ranges;
    GLsizei index_count{};
    GLenum index_type{GL_UNSIGNED_INT};
    std::size_t bytes{};
    ~Mesh3DState() {
        if (device && RenderAccess::make_current_noexcept(device)) {
            glDeleteVertexArrays(1, &vao);
            glDeleteBuffers(1, &vertices);
            glDeleteBuffers(1, &indices);
            glDeleteBuffers(1, &normals);
            glDeleteBuffers(1, &skin);
            glDeleteBuffers(1, &uv);
        }
    }
};
}

Mesh3D::Mesh3D() noexcept = default;
Mesh3D::~Mesh3D() = default;
Mesh3D::Mesh3D(Mesh3D&&) noexcept = default;
Mesh3D& Mesh3D::operator=(Mesh3D&&) noexcept = default;
Mesh3D::Mesh3D(std::unique_ptr<detail::Mesh3DState> state) noexcept : state_(std::move(state)) {}
Mesh3D::operator bool() const noexcept { return state_ != nullptr; }
std::size_t Mesh3D::triangle_count() const noexcept { return state_ ? static_cast<std::size_t>(state_->index_count) / 3 : 0; }
std::size_t Mesh3D::gpu_bytes() const noexcept { return state_ ? state_->bytes : 0; }

void Mesh3D::set_tint_mask(TintMask mask) {
    if (!state_) throw std::logic_error("uninitialized 3D mesh");
    state_->tint_mask = mask;
}

Renderer3D::Renderer3D(Renderer& renderer) : state_(std::make_unique<detail::Renderer3DState>()) {
    auto device = detail::RenderAccess::device(renderer);
    detail::RenderAccess::make_current(device);
    state_->device = std::move(device);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &state_->maximum_texture_size);
    // Reserve 16 vec4s for lighting and control uniforms. GLES 3 provides
    // at least 256 vectors. Bound the shared scratch buffer to 32 KiB.
    GLint vectors = 0;
    glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &vectors);
    state_->pose_vectors = static_cast<std::size_t>(std::clamp(vectors, 256, 2048) - 16);
    std::string shader(fragment_shader);
    shader.insert(shader.find('\n') + 1, "#define UNLIT\n");
    state_->program = detail::RenderAccess::compile_program(vertex_shader, shader.c_str());
    state_->mvp_uniform = glGetUniformLocation(state_->program, "mvp");
    state_->tint_uniform = glGetUniformLocation(state_->program, "tint");
    state_->textured_uniform = glGetUniformLocation(state_->program, "textured");
    state_->cutoff_uniform = glGetUniformLocation(state_->program, "material_alpha");
    check_gl("initializing 3D renderer");
}
Renderer3D::~Renderer3D() = default;

MeshTextureBatch::MeshTextureBatch(std::shared_ptr<detail::MeshTextureCache> cache) : cache_(std::move(cache)) {}
std::size_t MeshTextureBatch::uploads() const noexcept { return cache_ ? cache_->images.size() : 0; }
std::size_t MeshTextureBatch::reused() const noexcept { return cache_ ? cache_->hits : 0; }
std::size_t MeshTextureBatch::bytes_saved() const noexcept { return cache_ ? cache_->saved : 0; }

MeshTextureBatch Renderer3D::cache_textures() {
    auto cache = state_->texture_cache.lock();
    if (!cache) {
        cache = std::make_shared<detail::MeshTextureCache>();
        state_->texture_cache = cache;
    }
    return MeshTextureBatch(std::move(cache));
}

Mesh3D Renderer3D::create_mesh(const MeshData& data, const Mesh3D* texture_source) {
    if (texture_source && (!texture_source->state_ || texture_source->state_->device != state_->device ||
                           !texture_source->state_->textures || !data.textures.empty()))
        throw std::invalid_argument("expected texture slots from one mesh on the same renderer device");
    const auto texture_count = texture_source ? texture_source->state_->textures->size() : data.textures.size();
    static_assert(std::is_standard_layout_v<Vertex3D>);
    constexpr auto maximum = static_cast<std::size_t>(std::numeric_limits<GLsizei>::max());
    if (data.vertices.empty() || data.indices.empty() || data.indices.size() % 3 != 0 ||
        data.indices.size() > maximum || data.vertices.size() > maximum / sizeof(Vertex3D)) {
        throw std::invalid_argument("mesh needs nonempty, addressable vertices and triangle indices");
    }
    if (!std::ranges::all_of(data.vertices, detail::finite, &Vertex3D::position)) {
        throw std::invalid_argument("mesh positions must be finite");
    }
    std::uint32_t max_index = 0;
    for (auto index : data.indices) {
        if (index >= data.vertices.size()) throw std::invalid_argument("mesh index is out of bounds");
        max_index = std::max(max_index, index);
    }
    if (!data.texture_coordinates.empty() &&
        (data.texture_coordinates.size() != data.vertices.size() ||
         !std::ranges::all_of(data.texture_coordinates, [](Vec2 uv) {
             return std::isfinite(uv.x) && std::isfinite(uv.y);
         }))) {
        throw std::invalid_argument("mesh texture coordinates must match the vertices and be finite");
    }
    std::size_t covered = 0;
    for (const auto& range : data.draw_ranges) {
        if (range.first_index != covered || range.index_count == 0 || range.index_count % 3 != 0 ||
            range.index_count > data.indices.size() - covered || !std::isfinite(range.alpha_cutoff) ||
            (range.texture && (*range.texture >= texture_count || data.texture_coordinates.empty()))) {
            throw std::invalid_argument("invalid mesh draw range");
        }
        covered += range.index_count;
    }
    if (!data.draw_ranges.empty() && covered != data.indices.size()) {
        throw std::invalid_argument("mesh draw ranges must cover the index buffer");
    }
    // Signed normalized bytes give the retro lighting path four extra bytes
    // per vertex. Positions and colors keep their existing 16-byte stride.
    using PackedNormal = std::array<std::int8_t, 4>;
    std::unique_ptr<PackedNormal[]> packed_normals;
    if (!data.normals.empty()) {
        if (data.normals.size() != data.vertices.size()) {
            throw std::invalid_argument("lit meshes need one normal per vertex");
        }
        packed_normals = std::make_unique_for_overwrite<PackedNormal[]>(data.normals.size());
        const auto pack = [](float v) { return static_cast<std::int8_t>(std::lround(v * 127.0f)); };
        std::ranges::transform(data.normals, packed_normals.get(), [&](Vec3 value) {
            const Vec3 n = detail::unit_normal(value);
            if (n == Vec3{}) throw std::invalid_argument("mesh normals must be finite and nonzero");
            return PackedNormal{pack(n.x), pack(n.y), pack(n.z), 0};
        });
    }
    detail::RenderAccess::make_current(state_->device);
    if (packed_normals) state_->init_lit(!data.skin.empty());
    auto mesh = std::make_unique<detail::Mesh3DState>();
    mesh->device = state_->device;
    mesh->index_count = static_cast<GLsizei>(data.indices.size());
    const std::size_t vertex_bytes = data.vertices.size() * sizeof(Vertex3D);
    const bool short_indices = max_index <= std::numeric_limits<std::uint16_t>::max();
    const std::size_t index_size = short_indices ? sizeof(std::uint16_t) : sizeof(std::uint32_t);
    if (data.indices.size() > static_cast<std::size_t>(std::numeric_limits<GLsizeiptr>::max()) / index_size) {
        throw std::invalid_argument("index buffer size exceeds GPU addressable storage");
    }
    const std::size_t index_bytes = data.indices.size() * index_size;
    mesh->index_type = short_indices ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    mesh->bytes = vertex_bytes + index_bytes;
    glGenVertexArrays(1, &mesh->vao);
    glBindVertexArray(mesh->vao);
    glGenBuffers(1, &mesh->vertices);
    glBindBuffer(GL_ARRAY_BUFFER, mesh->vertices);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertex_bytes), data.vertices.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &mesh->indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->indices);
    if (short_indices) {
        // Small meshes halve index storage/bandwidth. Conversion happens once,
        // outside rendering; the public CPU format remains uniform uint32.
        std::vector<std::uint16_t> packed(data.indices.begin(), data.indices.end());
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(index_bytes), packed.data(), GL_STATIC_DRAW);
    } else {
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(index_bytes), data.indices.data(), GL_STATIC_DRAW);
    }
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex3D),
                          reinterpret_cast<const void*>(offsetof(Vertex3D, color)));
    if (!data.skin.empty()) {
        if (!packed_normals || data.skin.size() != data.vertices.size())
            throw std::invalid_argument("skinning requires weights and normals for every vertex");
        mesh->influences = 1;
        for (const auto& vertex : data.skin) {
            check_weights(vertex);
            const auto& w = vertex.weights;
            if (w[2] != 0 || w[3] != 0) mesh->influences = 4;
            else if (w[0] != 1 || w[1] != 0) mesh->influences = std::max(mesh->influences, 2);
            for (const auto joint : vertex.joints) {
                if (joint >= max_skin_joints) throw std::invalid_argument("joint exceeds shader limit");
                mesh->required_joints = std::max(mesh->required_joints, std::size_t(joint) + 1);
            }
        }
        if (mesh->influences == 1) {
            // A rigid part needs only its joint ID. Reuse the unused normal byte.
            static_assert(max_skin_joints <= 128);
            for (std::size_t i = 0; i < data.skin.size(); ++i)
                packed_normals[i][3] = static_cast<std::int8_t>(data.skin[i].joints[0]);
        } else {
            // Keep authored float precision even for the two-joint layout.
            const auto upload = [&](const auto* vertices) {
                using Vertex = std::remove_cvref_t<decltype(*vertices)>;
                const auto bytes = data.skin.size() * sizeof(Vertex);
                mesh->bytes += bytes;
                glGenBuffers(1, &mesh->skin);
                glBindBuffer(GL_ARRAY_BUFFER, mesh->skin);
                glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), vertices, GL_STATIC_DRAW);
                glEnableVertexAttribArray(4);
                glVertexAttribIPointer(4, mesh->influences, GL_UNSIGNED_BYTE, sizeof(Vertex), nullptr);
                glEnableVertexAttribArray(5);
                glVertexAttribPointer(5, mesh->influences, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                                      reinterpret_cast<void*>(offsetof(Vertex, weights)));
            };
            if (mesh->influences == 2) {
                struct Pair { std::array<std::uint8_t, 4> joints; std::array<float, 2> weights; };
                auto pairs = std::make_unique_for_overwrite<Pair[]>(data.skin.size());
                std::ranges::transform(data.skin, pairs.get(), [](const SkinVertex& v) {
                    return Pair{v.joints, {v.weights[0], v.weights[1]}};
                });
                upload(pairs.get());
            } else upload(data.skin.data());
        }
    }
    if (packed_normals) {
        const auto bytes = data.normals.size() * sizeof(PackedNormal);
        mesh->bytes += bytes;
        glGenBuffers(1, &mesh->normals);
        glBindBuffer(GL_ARRAY_BUFFER, mesh->normals);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), packed_normals.get(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_BYTE, GL_TRUE, sizeof(PackedNormal), nullptr);
        if (mesh->influences == 1) {
            glEnableVertexAttribArray(4);
            glVertexAttribIPointer(4, 1, GL_UNSIGNED_BYTE, sizeof(PackedNormal), reinterpret_cast<void*>(3));
        }
    }
    if (!data.texture_coordinates.empty()) {
        const auto bytes = data.texture_coordinates.size() * sizeof(Vec2);
        mesh->bytes += bytes;
        glGenBuffers(1, &mesh->uv);
        glBindBuffer(GL_ARRAY_BUFFER, mesh->uv);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), data.texture_coordinates.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(Vec2), nullptr);
    }
    if (texture_source) {
        mesh->textures = texture_source->state_->textures;
    } else if (!data.textures.empty()) {
        mesh->textures = std::make_shared<detail::TextureSet>();
        mesh->textures->reserve(texture_count);
        const auto cache = state_->texture_cache.lock();
        glActiveTexture(GL_TEXTURE0);
        for (const auto& texture : data.textures)
            mesh->textures->push_back(detail::acquire_image(*state_, texture, cache.get()));
    }
    if (data.draw_ranges.empty()) {
        mesh->single = {0, mesh->index_count, 0, -1, range_bounds(data, data.indices)};
    } else {
        if (data.draw_ranges.size() > 1) mesh->ranges.resize(data.draw_ranges.size());
        auto* ranges = mesh->ranges.empty() ? &mesh->single : mesh->ranges.data();
        for (const auto& range : data.draw_ranges) {
            const auto indices = std::span(data.indices).subspan(range.first_index, range.index_count);
            *ranges++ = {range.first_index * index_size, static_cast<GLsizei>(range.index_count),
                         range.texture ? (*mesh->textures)[*range.texture]->id : 0u, range.alpha_cutoff,
                         range_bounds(data, indices), range.alpha_blend};
        }
    }
    check_gl("uploading static 3D mesh");
    return Mesh3D(std::move(mesh));
}

namespace detail {
static void draw_ranges(const Mesh3DState* mesh, std::span<const Mesh3DState::DrawRange> ranges,
                        GLint textured_location, GLint cutoff_location, auto visible, GLsizei copies, Blend blend) {
    const auto& device = mesh->device;
    auto first = ranges.begin();
    glBindVertexArray(mesh->vao);
    bool textured = first->texture != 0;
    float cutoff = first->alpha_cutoff;
    bool blended = first->alpha_blend;
    if (blended && blend == Blend::opaque) RenderAccess::set_mesh_blend(device, Blend::alpha);
    glUniform1i(textured_location, textured);
    glUniform2f(cutoff_location, cutoff, blended ? 1.f : 0.f);
    GLuint bound_texture = 0;
    for (auto it = first; it != ranges.end(); ++it) {
        const auto& range = *it;
        if (it != first && !visible(range)) continue;
        const bool uses_texture = range.texture != 0;
        if (uses_texture != textured) {
            textured = uses_texture;
            glUniform1i(textured_location, textured);
        }
        if (range.alpha_cutoff != cutoff || range.alpha_blend != blended) {
            if (range.alpha_blend != blended && blend == Blend::opaque)
                RenderAccess::set_mesh_blend(device, range.alpha_blend ? Blend::alpha : Blend::opaque);
            cutoff = range.alpha_cutoff;
            blended = range.alpha_blend;
            glUniform2f(cutoff_location, cutoff, blended ? 1.f : 0.f);
        }
        if (uses_texture && bound_texture != range.texture) {
            if (bound_texture == 0) glActiveTexture(GL_TEXTURE0);
            bound_texture = range.texture;
            glBindTexture(GL_TEXTURE_2D, bound_texture);
        }
        const auto offset = reinterpret_cast<const void*>(range.index_offset);
        // Preserve index order. A culled gap or a material change ends the
        // run, but adjacent visible chunks need only one driver submission.
        GLsizei count = range.index_count;
        while (it + 1 != ranges.end() && it[1].texture == range.texture &&
               it[1].alpha_cutoff == cutoff && it[1].alpha_blend == blended && visible(it[1])) {
            count += (++it)->index_count;
        }
        if (copies == 1) glDrawElements(GL_TRIANGLES, count, mesh->index_type, offset);
        else glDrawElementsInstanced(GL_TRIANGLES, count, mesh->index_type, offset, copies);
        RenderAccess::record_triangles(device, static_cast<std::size_t>(count) / 3 * static_cast<std::size_t>(copies));
    }
}
}

void detail::Renderer3DState::submit(const Mesh3DState* mesh, const Mat4& mvp, bool cull, bool mirrored,
                                     GLint textured_location, GLint cutoff_location, auto in_bounds, auto setup, std::span<const Mat4> palette, Blend blend) {
    if (!mesh || mesh->device != device) {
        throw std::invalid_argument("3D mesh is empty or belongs to another graphics context");
    }
    const Frustum frustum(mvp);
    const auto ranges = mesh->ranges.empty() ? std::span(&mesh->single, 1) : std::span(mesh->ranges);
    const auto visible = [&](const auto& range) {
        return frustum.visible(range.bounds, palette) && in_bounds(range.bounds);
    };
    auto first = std::ranges::find_if(ranges, visible);
    RenderAccess::prepare_3d(device, first != ranges.end(), cull, mirrored, blend);
    if (first == ranges.end()) return;

    setup();
    draw_ranges(mesh, std::span(first, ranges.end()), textured_location, cutoff_location, visible, 1, blend);
}

void Renderer3D::draw(const Mesh3D& mesh, const Mat4& mvp, Color tint, bool cull_back_faces, Blend blend) {
    if (blend != Blend::opaque && blend != Blend::alpha && blend != Blend::additive)
        throw std::invalid_argument("invalid 3D blend mode");
    state_->submit(mesh.state_.get(), mvp, cull_back_faces, false,
                   state_->textured_uniform, state_->cutoff_uniform, [](const auto&) { return true; }, [&] {
        detail::RenderAccess::use_mesh_program(state_->device, state_->program);
        glUniformMatrix4fv(state_->mvp_uniform, 1, GL_FALSE, mvp.values.data());
        glUniform4f(state_->tint_uniform, tint.r * channel, tint.g * channel, tint.b * channel,
                    blend == Blend::opaque ? -1.f : tint.a * channel);
    }, {}, blend);
}

void Renderer3D::draw_instances(const Mesh3D& mesh, std::span<const UnlitInstance> instances,
                                bool cull_back_faces, Blend blend) {
    if (instances.empty()) return;
    if (blend != Blend::opaque && blend != Blend::alpha && blend != Blend::additive)
        throw std::invalid_argument("invalid 3D blend mode");
    const auto* data = mesh.state_.get();
    if (!data || data->device != state_->device)
        throw std::invalid_argument("3D mesh is empty or belongs to another graphics context");
    // A draw per material would reorder overlapping transparent surfaces.
    if (instances.size() == 1 || !data->ranges.empty()) {
        for (const auto& item : instances) draw(mesh, item.mvp, item.tint, cull_back_faces, blend);
        return;
    }
    detail::RenderAccess::prepare_3d(state_->device, false, false, false, blend);
    constexpr std::size_t stride = 5;
    std::array<float, unlit_vectors*4> stream;
    std::size_t count = 0;
    const auto flush = [&] {
        if (!count) return;
        detail::RenderAccess::prepare_3d(state_->device, true, cull_back_faces, false, blend);
        if (!state_->unlit_copies) state_->init_unlit_copies();
        detail::RenderAccess::use_mesh_program(state_->device, state_->unlit_copies);
        glUniform4fv(state_->unlit_poses, static_cast<GLsizei>(count*stride), stream.data());
        detail::draw_ranges(data, std::span(&data->single, 1), state_->unlit_textured, state_->unlit_cutoff,
                            [](const auto&) { return true; }, static_cast<GLsizei>(count), blend);
        count = 0;
    };
    for (const auto& [mvp, tint] : instances) {
        if (!Frustum(mvp).visible(data->single.bounds, {})) continue;
        auto* out = std::copy_n(mvp.values.data(), 16, stream.data() + 4*stride*count);
        *out++ = tint.r * channel;
        *out++ = tint.g * channel;
        *out++ = tint.b * channel;
        *out = blend == Blend::opaque ? -1.f : tint.a * channel;
        if (++count == unlit_vectors/stride) flush();
    }
    flush();
}

static detail::NormalTransform checked_normal(const Mat4& model, Vec2 texture_offset) {
    if (!std::isfinite(texture_offset.x) || !std::isfinite(texture_offset.y))
        throw std::invalid_argument("texture offset must be finite");
    const auto& m = model.values;
    if (m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1) {
        throw std::invalid_argument("lit model matrix must be affine");
    }
    const auto normal = detail::normal_transform({m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]});
    if (!normal.valid) throw std::invalid_argument("lit model transform must be invertible");
    return normal;
}

static Vec3 checked_light(Vec3 eye, const PhongLighting& light, const std::optional<DistanceFog>& fog, float dissolve) {
    const Vec3 direction = detail::unit_normal(light.toward_light);
    const auto strength = [](float value) { return value >= 0 && value <= 1; };
    if (!strength(dissolve) || !detail::finite(eye) || direction == Vec3{} || !strength(light.ambient) ||
        !strength(light.diffuse) || !strength(light.specular) ||
        !std::isfinite(light.shininess) || light.shininess <= 0) {
        throw std::invalid_argument("invalid Phong lighting parameters");
    }
    if (fog && (!std::isfinite(fog->start_distance) || !std::isfinite(fog->end_distance) ||
                fog->start_distance < 0.0f || fog->end_distance <= fog->start_distance)) {
        throw std::invalid_argument("fog requires finite distances with 0 <= start < end");
    }
    return direction;
}

static void upload_light(detail::Renderer3DState::LitProgram& lit, Vec3 eye, const PhongLighting& light,
                         Vec3 direction, const std::optional<DistanceFog>& fog) {
    const detail::Renderer3DState::Lighting next{eye, light, fog};
    if (lit.lighting == next) return;
    lit.lighting = next;
    glUniform3f(lit.eye, eye.x, eye.y, eye.z);
    glUniform3f(lit.direction, direction.x, direction.y, direction.z);
    upload_color(lit.color, light.light_color);
    glUniform4f(lit.phong, light.ambient, light.diffuse, light.specular, light.shininess);
    if (fog) {
        glUniform2f(lit.fog_range, fog->start_distance, fog->end_distance);
        upload_color(lit.fog_color, fog->color);
    } else {
        glUniform2f(lit.fog_range, 0.0f, 0.0f);
    }
}

void Renderer3D::draw_lit(const Mesh3D& mesh, const Mat4& model, const Mat4& view_projection,
                          Vec3 eye, const PhongLighting& light, Color tint, bool cull_back_faces,
                          const std::optional<DistanceFog>& fog, std::span<const Mat4> palette, float dissolve,
                          Vec2 texture_offset, const PlanarOverlay* overlay) {
    if (!mesh.state_ || !mesh.state_->normals) throw std::invalid_argument("lit drawing requires mesh normals");
    const auto normal = checked_normal(model, texture_offset);
    const auto direction = checked_light(eye, light, fog, dissolve);
    const Mat4 mvp = view_projection * model;
    if (palette.size() < mesh.state_->required_joints || palette.size() > max_skin_joints ||
        (mesh.state_->influences == 0) != palette.empty()) throw std::invalid_argument("palette does not match mesh");
    auto& lit = overlay ? (palette.empty() ? state_->projected : state_->animated_projected) :
                                (palette.empty() ? state_->regular : state_->animated);
    const Rect* bounds = nullptr;
    if (overlay) {
        const auto valid = [](Rect r) {
            return r.width > 0 && r.height > 0 && std::isfinite(r.width) && std::isfinite(r.height) &&
                   std::isfinite(r.x) && std::isfinite(r.y);
        };
        if (!overlay->mask || overlay->mask.device_ != state_->device || overlay->mask.format() != TextureFormat::mask8 ||
            !valid(overlay->area) || (overlay->draw_bounds && !valid(*overlay->draw_bounds)))
            throw std::invalid_argument("planar overlay requires a mask from this renderer and a finite positive area");
        if (palette.empty() && overlay->draw_bounds) bounds = &*overlay->draw_bounds;
    }
    // A second Renderer3D on this device can draw a mesh it did not
    // upload. Its own shader may still need linking, even without a mask.
    if (!lit.id) {
        detail::RenderAccess::make_current(state_->device);
        state_->init_lit(!palette.empty(), false, overlay != nullptr);
    }
    const auto in_bounds = [&](const Frustum::Box& box) {
        if (!bounds) return true;
        const auto& m = model.values;
        const auto overlaps = [&](std::size_t i, float start, float length) {
            const Vec3 axis{m[i],m[i+4],m[i+8]};
            const Vec3 absolute{std::abs(axis.x),std::abs(axis.y),std::abs(axis.z)};
            const float center = dot(axis, box.center) + m[i+12];
            const float radius = dot(absolute, box.extent);
            return center + radius >= start && center - radius <= start + length;
        };
        return overlaps(0, bounds->x, bounds->width) && overlaps(2, bounds->y, bounds->height);
    };
    state_->submit(mesh.state_.get(), mvp, cull_back_faces, normal.mirrored, lit.textured, lit.cutoff, in_bounds, [&] {
        detail::RenderAccess::use_mesh_program(state_->device, lit.id);
        if (overlay) {
            const auto& r = overlay->area;
            const auto c = overlay->color;
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, overlay->mask.id_);
            glActiveTexture(GL_TEXTURE0);
            glUniform1i(lit.overlay_image, 1);
            glUniform4f(lit.overlay_uv, (eye.x-r.x)/r.width, (eye.z-r.y)/r.height, 1/r.width, 1/r.height);
            glUniform4f(lit.overlay_color, c.r*channel, c.g*channel, c.b*channel, c.a*channel);
        }
        // Both uniforms start at zero on link. An ordinary opaque model
        // only needs an update after a fade or a scrolling surface.
        if (lit.last_dissolve != dissolve) {
            glUniform1f(lit.dissolve, dissolve);
            lit.last_dissolve = dissolve;
        }
        if (lit.last_offset != texture_offset) {
            glUniform2f(lit.texture_offset, texture_offset.x, texture_offset.y);
            lit.last_offset = texture_offset;
        }
        if (!palette.empty()) {
            glUniform1i(lit.influences, mesh.state_->influences);
            glUniformMatrix4fv(lit.bones, static_cast<GLsizei>(palette.size()), GL_FALSE, palette[0].values.data());
        }
        glUniformMatrix4fv(lit.mvp, 1, GL_FALSE, mvp.values.data());
        glUniformMatrix4fv(lit.model, 1, GL_FALSE, model.values.data());
        glUniformMatrix3fv(lit.normal, 1, GL_FALSE, normal.matrix.data());
        glUniform4f(lit.tint, tint.r * channel, tint.g * channel, tint.b * channel,
                    static_cast<float>(mesh.state_->tint_mask));
        upload_light(lit, eye, light, direction, fog);
    }, palette);
}

// Match affine_at() in the vertex shader. Keep the MVP projective, but
// omit the constant bottom row of each model and skeletal transform.
static float* pack_affine(float* out, const Mat4& transform) {
    const auto& m = transform.values;
    for (unsigned column = 0; column < 3; ++column) {
        out = std::copy_n(m.data() + 4*column, 3, out);
        *out++ = m[12+column];
    }
    return out;
}

void Renderer3D::draw_lit_instances(const Mesh3D& mesh, std::span<const LitInstance> instances,
                                    const Mat4& view_projection, Vec3 eye, const PhongLighting& light,
                                    bool cull_back_faces, const std::optional<DistanceFog>& fog,
                                    std::span<const Mat4> palettes) {
    if (instances.empty() && palettes.empty()) return;
    if (instances.size() == 1) {
        const auto& instance = instances.front();
        draw_lit(mesh, instance.model, view_projection, eye, light, instance.tint, cull_back_faces,
                 fog, palettes, instance.dissolve, instance.texture_offset);
        return;
    }
    const auto* data = mesh.state_.get();
    if (!data || !data->normals || data->device != state_->device)
        throw std::invalid_argument("lit instances require a mesh with normals on this renderer");
    if (instances.empty() || palettes.size() % instances.size())
        throw std::invalid_argument("one equal-sized palette required per instance");
    const auto joints = palettes.size() / instances.size();
    if (joints < data->required_joints || joints > max_skin_joints || (data->influences == 0) != palettes.empty())
        throw std::invalid_argument("palette does not match mesh");
    const auto direction = checked_light(eye, light, fog, 0);
    const auto ranges = data->ranges.empty() ? std::span(&data->single, 1) : std::span(data->ranges);
    detail::RenderAccess::prepare_3d(state_->device, false, false, false, Blend::opaque);

    // Match the shader's vec4 layout. Pack only visible poses and keep the
    // stream bounded even for a large formation or a 48-joint skeleton.
    const std::size_t stride = 11 + 3*joints;
    const auto capacity = state_->batch_vectors(joints != 0) / stride;
    if (!state_->pose_stream)
        state_->pose_stream = std::make_unique_for_overwrite<float[]>(4*state_->pose_vectors);
    auto* const stream = state_->pose_stream.get();
    std::size_t count = 0;
    bool mirrored = false;
    bool started = false;
    auto& lit = joints ? state_->animated_copies : state_->copies;
    const auto flush = [&] {
        if (!count) return;
        detail::RenderAccess::prepare_3d(state_->device, true, cull_back_faces, mirrored, Blend::opaque);
        if (!started) {
            state_->init_lit(joints != 0, true);
            detail::RenderAccess::use_mesh_program(state_->device, lit.id);
            glUniform1i(lit.stride, static_cast<GLint>(stride));
            if (joints) glUniform1i(lit.influences, data->influences);
            upload_light(lit, eye, light, direction, fog);
            started = true;
        }
        glUniform4fv(lit.poses, static_cast<GLsizei>(stride * count), stream);
        detail::draw_ranges(data, ranges, lit.textured, lit.cutoff,
                            [](const auto&) { return true; }, static_cast<GLsizei>(count), Blend::opaque);
        count = 0;
    };
    for (std::size_t i = 0; i < instances.size(); ++i) {
        const auto& [model, tint, uv, dissolve] = instances[i];
        if (!(dissolve >= 0 && dissolve <= 1)) throw std::invalid_argument("invalid instance dissolve");
        const auto normal = checked_normal(model, uv);
        const auto mvp = view_projection * model;
        const Frustum frustum(mvp);
        const auto palette = palettes.subspan(i*joints, joints);
        if (std::ranges::none_of(ranges, [&](const auto& r) { return frustum.visible(r.bounds, palette); })) continue;
        if (count == capacity || (cull_back_faces && mirrored != normal.mirrored)) flush();
        mirrored = normal.mirrored;
        auto* out = stream + 4*stride*count++;
        out = std::copy_n(mvp.values.data(), 16, out);
        out = pack_affine(out, model);
        // Fill the spare W components of the normal transform.
        const float params[]{uv.x, uv.y, dissolve};
        for (unsigned column = 0; column < 3; ++column) {
            out = std::copy_n(normal.matrix.data() + 3*column, 3, out);
            *out++ = params[column];
        }
        *out++ = tint.r * channel;
        *out++ = tint.g * channel;
        *out++ = tint.b * channel;
        *out++ = static_cast<float>(data->tint_mask);
        for (const auto& joint : palette) out = pack_affine(out, joint);
    }
    flush();
}

} // namespace simplegl
