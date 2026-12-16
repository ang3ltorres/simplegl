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
#include <utility>

namespace simplegl {
namespace {
constexpr const char* vertex_shader = R"glsl(#version 300 es
precision highp float;
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
uniform mat4 mvp;
uniform vec3 tint;
layout(location = 3) in vec2 texcoord;
out highp vec2 uv;
out highp vec3 eye_offset;
out mediump float opacity;
out mediump vec3 vertex_color;
void main() {
    uv = texcoord;
    eye_offset = vec3(0.0);
    opacity = color.a;
    gl_Position = mvp * vec4(position, 1.0);
    vertex_color = color.rgb * tint;
}
)glsl";
constexpr const char* lit_vertex_shader = R"glsl(#version 300 es
precision highp float;
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec3 normal;
uniform mat4 mvp;
uniform mat4 model;
uniform mat3 normal_transform;
uniform vec3 tint;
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
    uv = texcoord;
    opacity = color.a;
    gl_Position = mvp * vec4(position, 1.0);
    vec3 world = (model * vec4(position, 1.0)).xyz;
    vec3 n = normalize(normal_transform * normal);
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
    vec3 albedo = color.rgb * tint;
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
uniform sampler2D base_image;
uniform bool textured;
uniform float alpha_cutoff;
uniform highp vec2 fog_range;
uniform vec3 fog_color;
out vec4 output_color;
void main() {
    vec4 texel = textured ? texture(base_image, uv) : vec4(1.0);
    if (alpha_cutoff >= 0.0 && texel.a * opacity < alpha_cutoff) discard;
    vec3 color = vertex_color * texel.rgb;
    if (fog_range.y > 0.0) {
        highp float fog = smoothstep(fog_range.x, fog_range.y, length(eye_offset));
        color = mix(color, fog_color, fog);
    }
    output_color = vec4(color, 1.0);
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
void upload_texture(GLuint& id, const MeshTexture& texture, GLint maximum) {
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

    bool visible(const Box& box) const noexcept {
        const float margin = tolerance * box.scale;
        for (const auto& [normal, offset] : planes) {
            const Vec3 absolute{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
            if (dot(normal, box.center) + offset + dot(absolute, box.extent) < -margin) return false;
        }
        return true;
    }
};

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

namespace detail {
struct Renderer3DState {
    struct LitProgram {
        GLuint id{};
        GLint mvp{}, model{}, normal{}, tint{}, eye{}, direction{}, color{}, phong{}, textured{}, cutoff{};
        GLint fog_range{}, fog_color{};
    };
    std::shared_ptr<Device> device;
    GLuint program{};
    GLint mvp_uniform{};
    GLint tint_uniform{}, textured_uniform{}, cutoff_uniform{};
    LitProgram lit;

    void submit(const Mesh3DState* mesh, const Mat4& mvp, bool cull, bool mirrored,
                GLint textured_location, GLint cutoff_location, auto setup);

    void init_lit() {
        if (lit.id) return;
        lit.id = RenderAccess::compile_program(lit_vertex_shader, fragment_shader);
        lit.mvp = glGetUniformLocation(lit.id, "mvp");
        lit.model = glGetUniformLocation(lit.id, "model");
        lit.normal = glGetUniformLocation(lit.id, "normal_transform");
        lit.tint = glGetUniformLocation(lit.id, "tint");
        lit.eye = glGetUniformLocation(lit.id, "eye");
        lit.direction = glGetUniformLocation(lit.id, "toward_light");
        lit.color = glGetUniformLocation(lit.id, "light_color");
        lit.phong = glGetUniformLocation(lit.id, "phong");
        lit.textured = glGetUniformLocation(lit.id, "textured");
        lit.cutoff = glGetUniformLocation(lit.id, "alpha_cutoff");
        lit.fog_range = glGetUniformLocation(lit.id, "fog_range");
        lit.fog_color = glGetUniformLocation(lit.id, "fog_color");
    }

    ~Renderer3DState() {
        if (device && RenderAccess::make_current_noexcept(device)) {
            glDeleteProgram(program);
            glDeleteProgram(lit.id);
        }
    }
};
struct Mesh3DState {
    struct DrawRange {
        std::uintptr_t index_offset;
        GLsizei index_count;
        GLuint texture;
        float alpha_cutoff;
        Frustum::Box bounds;
    };
    std::shared_ptr<Device> device;
    GLuint vao{};
    GLuint vertices{};
    GLuint indices{};
    GLuint normals{};
    GLuint uv{};
    std::vector<GLuint> textures;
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
            glDeleteBuffers(1, &uv);
            for (const GLuint id : textures) glDeleteTextures(1, &id);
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

Renderer3D::Renderer3D(Renderer& renderer) : state_(std::make_unique<detail::Renderer3DState>()) {
    auto device = detail::RenderAccess::device(renderer);
    detail::RenderAccess::make_current(device);
    state_->device = std::move(device);
    state_->program = detail::RenderAccess::compile_program(vertex_shader, fragment_shader);
    state_->mvp_uniform = glGetUniformLocation(state_->program, "mvp");
    state_->tint_uniform = glGetUniformLocation(state_->program, "tint");
    state_->textured_uniform = glGetUniformLocation(state_->program, "textured");
    state_->cutoff_uniform = glGetUniformLocation(state_->program, "alpha_cutoff");
    check_gl("initializing 3D renderer");
}
Renderer3D::~Renderer3D() = default;

Mesh3D Renderer3D::create_mesh(const MeshData& data) {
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
            (range.texture && (*range.texture >= data.textures.size() || data.texture_coordinates.empty()))) {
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
    if (packed_normals) state_->init_lit();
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
    if (packed_normals) {
        const auto bytes = data.normals.size() * sizeof(PackedNormal);
        mesh->bytes += bytes;
        glGenBuffers(1, &mesh->normals);
        glBindBuffer(GL_ARRAY_BUFFER, mesh->normals);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), packed_normals.get(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_BYTE, GL_TRUE, sizeof(PackedNormal), nullptr);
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
    mesh->textures.resize(data.textures.size());
    if (!data.textures.empty()) {
        GLint maximum_texture_size = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximum_texture_size);
        glActiveTexture(GL_TEXTURE0);
        for (std::size_t i = 0; i < data.textures.size(); ++i) {
            upload_texture(mesh->textures[i], data.textures[i], maximum_texture_size);
        }
    }
    if (data.draw_ranges.empty()) {
        mesh->single = {0, mesh->index_count, 0, -1, range_bounds(data, data.indices)};
    } else {
        if (data.draw_ranges.size() > 1) mesh->ranges.resize(data.draw_ranges.size());
        auto* ranges = mesh->ranges.empty() ? &mesh->single : mesh->ranges.data();
        for (const auto& range : data.draw_ranges) {
            const auto indices = std::span(data.indices).subspan(range.first_index, range.index_count);
            *ranges++ = {range.first_index * index_size, static_cast<GLsizei>(range.index_count),
                         range.texture ? mesh->textures[*range.texture] : 0u, range.alpha_cutoff,
                         range_bounds(data, indices)};
        }
    }
    check_gl("uploading static 3D mesh");
    return Mesh3D(std::move(mesh));
}

void detail::Renderer3DState::submit(const Mesh3DState* mesh, const Mat4& mvp, bool cull, bool mirrored,
                                     GLint textured_location, GLint cutoff_location, auto setup) {
    if (!mesh || mesh->device != device) {
        throw std::invalid_argument("3D mesh is empty or belongs to another graphics context");
    }
    const Frustum frustum(mvp);
    const auto ranges = mesh->ranges.empty() ? std::span(&mesh->single, 1) : std::span(mesh->ranges);
    const auto visible = [&](const auto& range) { return frustum.visible(range.bounds); };
    auto first = std::ranges::find_if(ranges, visible);
    RenderAccess::prepare_3d(device, first != ranges.end(), cull, mirrored);
    if (first == ranges.end()) return;

    setup();
    glBindVertexArray(mesh->vao);
    bool textured = first->texture != 0;
    float cutoff = first->alpha_cutoff;
    glUniform1i(textured_location, textured);
    glUniform1f(cutoff_location, cutoff);
    GLuint bound_texture = 0;
    for (auto it = first; it != ranges.end(); ++it) {
        const auto& range = *it;
        if (it != first && !visible(range)) continue;
        const bool uses_texture = range.texture != 0;
        if (uses_texture != textured) {
            textured = uses_texture;
            glUniform1i(textured_location, textured);
        }
        if (range.alpha_cutoff != cutoff) {
            cutoff = range.alpha_cutoff;
            glUniform1f(cutoff_location, cutoff);
        }
        if (uses_texture && bound_texture != range.texture) {
            if (bound_texture == 0) glActiveTexture(GL_TEXTURE0);
            bound_texture = range.texture;
            glBindTexture(GL_TEXTURE_2D, bound_texture);
        }
        const auto offset = reinterpret_cast<const void*>(range.index_offset);
        glDrawElements(GL_TRIANGLES, range.index_count, mesh->index_type, offset);
        RenderAccess::record_triangles(device, static_cast<std::size_t>(range.index_count) / 3);
    }
}

void Renderer3D::draw(const Mesh3D& mesh, const Mat4& mvp, Color tint, bool cull_back_faces) {
    state_->submit(mesh.state_.get(), mvp, cull_back_faces, false,
                   state_->textured_uniform, state_->cutoff_uniform, [&] {
        glUseProgram(state_->program);
        glUniformMatrix4fv(state_->mvp_uniform, 1, GL_FALSE, mvp.values.data());
        upload_color(state_->tint_uniform, tint);
    });
}

void Renderer3D::draw_lit(const Mesh3D& mesh, const Mat4& model, const Mat4& view_projection,
                          Vec3 eye, const PhongLighting& light, Color tint, bool cull_back_faces,
                          const std::optional<DistanceFog>& fog) {
    if (!mesh.state_ || !mesh.state_->normals) throw std::invalid_argument("lit drawing requires mesh normals");
    const auto& m = model.values;
    if (m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1) {
        throw std::invalid_argument("lit model matrix must be affine");
    }
    const auto normal = detail::normal_transform({m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]});
    if (!normal.valid) throw std::invalid_argument("lit model transform must be invertible");
    const Vec3 direction = detail::unit_normal(light.toward_light);
    const auto strength = [](float value) { return value >= 0 && value <= 1; };
    if (!detail::finite(eye) || direction == Vec3{} || !strength(light.ambient) ||
        !strength(light.diffuse) || !strength(light.specular) ||
        !std::isfinite(light.shininess) || light.shininess <= 0) {
        throw std::invalid_argument("invalid Phong lighting parameters");
    }
    if (fog && (!std::isfinite(fog->start_distance) || !std::isfinite(fog->end_distance) ||
                fog->start_distance < 0.0f || fog->end_distance <= fog->start_distance)) {
        throw std::invalid_argument("fog requires finite distances with 0 <= start < end");
    }
    const Mat4 mvp = view_projection * model;
    const auto& lit = state_->lit;
    state_->submit(mesh.state_.get(), mvp, cull_back_faces, normal.mirrored, lit.textured, lit.cutoff, [&] {
        glUseProgram(lit.id);
        glUniformMatrix4fv(lit.mvp, 1, GL_FALSE, mvp.values.data());
        glUniformMatrix4fv(lit.model, 1, GL_FALSE, model.values.data());
        glUniformMatrix3fv(lit.normal, 1, GL_FALSE, normal.matrix.data());
        upload_color(lit.tint, tint);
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
    });
}

} // namespace simplegl
