#include <simplegl/mesh3d.hpp>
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
out mediump vec3 vertex_color;
void main() {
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
out mediump vec3 vertex_color;
void main() {
    gl_Position = mvp * vec4(position, 1.0);
    vec3 world = (model * vec4(position, 1.0)).xyz;
    vec3 n = normalize(normal_transform * normal);
    vec3 to_eye = eye - world;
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
out vec4 output_color;
void main() {
    output_color = vec4(vertex_color, 1.0);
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
}

namespace detail {
struct Renderer3DState {
    struct LitProgram {
        GLuint id{};
        GLint mvp{}, model{}, normal{}, tint{}, eye{}, direction{}, color{}, phong{};
    };
    std::shared_ptr<Device> device;
    GLuint program{};
    GLint mvp_uniform{};
    GLint tint_uniform{};
    LitProgram lit;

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
    }

    ~Renderer3DState() {
        if (device && RenderAccess::make_current_noexcept(device)) {
            glDeleteProgram(program);
            glDeleteProgram(lit.id);
        }
    }
};
struct Mesh3DState {
    std::shared_ptr<Device> device;
    GLuint vao{};
    GLuint vertices{};
    GLuint indices{};
    GLuint normals{};
    GLsizei index_count{};
    GLenum index_type{GL_UNSIGNED_INT};
    std::size_t bytes{};
    ~Mesh3DState() {
        if (device && RenderAccess::make_current_noexcept(device)) {
            glDeleteVertexArrays(1, &vao);
            glDeleteBuffers(1, &vertices);
            glDeleteBuffers(1, &indices);
            glDeleteBuffers(1, &normals);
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
    check_gl("uploading static 3D mesh");
    return Mesh3D(std::move(mesh));
}

void Renderer3D::prepare_draw(const Mesh3D& mesh, const Mat4& mvp, bool cull_back_faces, bool mirrored) {
    if (!mesh.state_ || mesh.state_->device != state_->device) {
        throw std::invalid_argument("3D mesh is empty or belongs to another graphics context");
    }
    if (!std::ranges::all_of(mvp.values, [](float value) { return std::isfinite(value); })) {
        throw std::invalid_argument("model/view/projection matrix must be finite");
    }
    const Size frame = detail::RenderAccess::prepare_3d(state_->device);
    glViewport(0, 0, frame.width, frame.height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    if (cull_back_faces) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(mirrored ? GL_CW : GL_CCW);
    } else glDisable(GL_CULL_FACE);
}

void Renderer3D::submit_draw(const Mesh3D& mesh) {
    glBindVertexArray(mesh.state_->vao);
    glDrawElements(GL_TRIANGLES, mesh.state_->index_count, mesh.state_->index_type, nullptr);
    detail::RenderAccess::record_triangles(state_->device, mesh.triangle_count());
}

void Renderer3D::draw(const Mesh3D& mesh, const Mat4& mvp, Color tint, bool cull_back_faces) {
    prepare_draw(mesh, mvp, cull_back_faces, false);
    glUseProgram(state_->program);
    glUniformMatrix4fv(state_->mvp_uniform, 1, GL_FALSE, mvp.values.data());
    upload_color(state_->tint_uniform, tint);
    submit_draw(mesh);
}

void Renderer3D::draw_lit(const Mesh3D& mesh, const Mat4& model, const Mat4& view_projection,
                          Vec3 eye, const PhongLighting& light, Color tint, bool cull_back_faces) {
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
    const Mat4 mvp = view_projection * model;
    prepare_draw(mesh, mvp, cull_back_faces, normal.mirrored);
    const auto& lit = state_->lit;
    glUseProgram(lit.id);
    glUniformMatrix4fv(lit.mvp, 1, GL_FALSE, mvp.values.data());
    glUniformMatrix4fv(lit.model, 1, GL_FALSE, model.values.data());
    glUniformMatrix3fv(lit.normal, 1, GL_FALSE, normal.matrix.data());
    upload_color(lit.tint, tint);
    glUniform3f(lit.eye, eye.x, eye.y, eye.z);
    glUniform3f(lit.direction, direction.x, direction.y, direction.z);
    upload_color(lit.color, light.light_color);
    glUniform4f(lit.phong, light.ambient, light.diffuse, light.specular, light.shininess);
    submit_draw(mesh);
}

} // namespace simplegl
