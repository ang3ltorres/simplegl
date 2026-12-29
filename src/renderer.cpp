#include <simplegl/simplegl.hpp>
#include "render_access.hpp"
#include "platform.hpp"

#include <SDL3/SDL.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace simplegl {
namespace {

[[noreturn]] void sdl_error(const char* operation) {
    throw std::runtime_error(std::string(operation) + ": " + SDL_GetError());
}

void check_gl(const char* operation) {
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        throw std::runtime_error(std::string(operation) + ": GL error " + std::to_string(error));
    }
}

void require_main_thread() {
    if (!SDL_IsMainThread()) {
        throw std::logic_error("simplegl must be used on the main thread");
    }
}

Vec2 validate_rect(Rect rect, bool allow_empty = true) {
    // A finite sum also guarantees both operands were finite.
    const Vec2 end{rect.x + rect.width, rect.y + rect.height};
    if (!std::isfinite(end.x) || !std::isfinite(end.y) || rect.width < 0 || rect.height < 0 ||
        (!allow_empty && (rect.width == 0 || rect.height == 0))) {
        throw std::invalid_argument("rectangle must be finite with nonnegative dimensions");
    }
    return end;
}

std::size_t pixel_count(Size size) {
    if (size.width <= 0 || size.height <= 0) {
        throw std::invalid_argument("image dimensions must be positive");
    }
    const auto width = static_cast<std::size_t>(size.width);
    const auto height = static_cast<std::size_t>(size.height);
    if (width > std::numeric_limits<std::size_t>::max() / sizeof(Color) / height) {
        throw std::invalid_argument("image dimensions overflow addressable memory");
    }
    return width * height;
}

void set_texture_filter(Filter filter) {
    if (filter != Filter::nearest && filter != Filter::linear) {
        throw std::invalid_argument("unknown texture filter");
    }
    const GLint value = filter == Filter::nearest ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, value);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, value);
}

constexpr const char* vertex_source = R"glsl(#version 300 es
precision highp float;
layout(location = 0) in vec2 axis_x;
layout(location = 1) in vec2 axis_y;
layout(location = 2) in vec2 translation;
layout(location = 3) in vec4 uv_rect;
layout(location = 4) in vec4 color;
uniform vec4 view_transform;
out highp vec2 texture_uv;
out mediump vec4 tint;
void main() {
    // Four strip vertices are generated without a separate vertex/index buffer.
    vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
    vec2 world = translation + axis_x * corner.x + axis_y * corner.y;
    gl_Position = vec4(world * view_transform.xy + view_transform.zw, 0.0, 1.0);
    texture_uv = uv_rect.xy + corner * uv_rect.zw;
    tint = color;
}
)glsl";

constexpr const char* fragment_source = R"glsl(#version 300 es
precision mediump float;
in highp vec2 texture_uv;
in mediump vec4 tint;
uniform sampler2D image;
uniform int image_kind; // 0 straight alpha, 1 premultiplied, 2 solid, 3 R8 coverage
uniform bool output_premultiplied;
out vec4 output_color;
void main() {
    // Valid sprite UVs are in [0,1]. A rectangle inside a textured batch
    // has a constant negative U and needs no lookup. 2D textures have one mip.
    vec4 sample_color = image_kind == 2 || texture_uv.x < -0.5
                        ? vec4(1.0) : textureLod(image, texture_uv, 0.0);
    // Offscreen compositing keeps associated (premultiplied) RGB, avoiding
    // dark edges when transparent layers are sampled, filtered and tinted.
    // ES 3 and WebGL 2 share R8 storage. Reading coverage here also keeps
    // a solid rectangle in a text batch fully opaque (sample_color.r = 1).
    if (image_kind == 3) {
        sample_color = output_premultiplied ? vec4(sample_color.r) : vec4(1.0, 1.0, 1.0, sample_color.r);
    } else if (image_kind == 1 && !output_premultiplied) {
        sample_color.rgb = sample_color.a > 0.0 ? sample_color.rgb / sample_color.a : vec3(0.0);
    } else if (image_kind == 0 && output_premultiplied) {
        sample_color.rgb *= sample_color.a;
    }
    output_color = sample_color * tint;
    if (output_premultiplied) output_color.rgb *= tint.a;
}
)glsl";

GLuint compile_shader(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
        std::array<char, 2048> log{};
        glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
        glDeleteShader(shader);
        throw std::runtime_error(std::string("shader compilation failed: ") + log.data());
    }
    return shader;
}

GLuint create_program(const char* vertex_text = vertex_source, const char* fragment_text = fragment_source) {
    const GLuint vertex = compile_shader(GL_VERTEX_SHADER, vertex_text);
    GLuint fragment = 0;
    GLuint program = 0;
    try {
        fragment = compile_shader(GL_FRAGMENT_SHADER, fragment_text);
        program = glCreateProgram();
        glAttachShader(program, vertex);
        glAttachShader(program, fragment);
        glLinkProgram(program);
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked == GL_FALSE) {
            std::array<char, 2048> log{};
            glGetProgramInfoLog(program, static_cast<GLsizei>(log.size()), nullptr, log.data());
            throw std::runtime_error(std::string("shader linking failed: ") + log.data());
        }
    } catch (...) {
        glDeleteProgram(program);
        glDeleteShader(fragment);
        glDeleteShader(vertex);
        throw;
    }
    glDetachShader(program, vertex);
    glDetachShader(program, fragment);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return program;
}

// An affine 2D transform takes six floats instead of a sixteen-float mat4.
// Color is normalized RGBA8. No alignment padding is sent to the GPU.
struct Instance {
    struct Pair { float x; float y; };
    struct UV { float x; float y; float width; float height; };
    Pair axis_x;
    Pair axis_y;
    Pair translation;
    std::array<std::uint8_t, 4> tint;
    UV uv; // Omitted for solid batches.
};
constexpr std::size_t solid_stride = offsetof(Instance, uv);
static_assert(solid_stride == 28);
static_assert(std::is_standard_layout_v<Instance>);
static_assert(std::is_trivially_copyable_v<Instance>);
static_assert(std::is_trivially_default_constructible_v<Instance>);
static_assert(sizeof(Instance) == 44);

} // namespace

namespace detail {

struct RenderTextureState {
    Texture image;
    GLuint framebuffer{};
    GLuint depth{};
    ~RenderTextureState();
};

struct Device {
    SDL_Window* window{};
    SDL_GLContext context{};
    bool video_initialized{};
    GLuint program{};
    GLuint vao{};
    GLuint solid_vao{};
    GLuint instance_buffer{};
    GLint view_uniform{-1};
    GLint image_kind_uniform{-1};
    GLint output_premultiplied_uniform{-1};
    GLint max_texture_size{};
    const char* gpu{};
    const char* version{};
    Size framebuffer{};
    bool vsync{};
    bool depth_enabled{};
    bool pipeline_3d{};
    Blend mesh_blend{Blend::opaque};
    GLuint mesh_program{};
    bool depth_writable() const noexcept { return pipeline_3d && mesh_blend == Blend::opaque; }
    bool culling{};
    bool clockwise{};
    RenderTextureState* target{}; // Non-owning; target destruction safely detaches.

    std::unique_ptr<std::byte[]> instances;
    std::size_t capacity{};
    std::size_t count{};
    GLuint batch_texture{}; // Zero denotes solid geometry.
    bool triangles{};
    enum class ImageKind : GLint { straight, premultiplied, solid, mask };
    ImageKind batch_kind{};
    // A sprite pass can span many font and image batches. Changing the view,
    // clip, target, blend mode or pipeline invalidates this state as a unit.
    std::optional<ImageKind> sprite_state;
    FrameStats frame_stats{};
    bool frame_active{};
    Rect view{};
    bool custom_view{};
    std::optional<PixelRect> clip;
    Blend blend{Blend::alpha};

    Size target_size() const noexcept { return target ? target->image.size() : framebuffer; }
    bool target_has_depth() const noexcept { return target ? target->depth != 0 : depth_enabled; }
    GLuint target_framebuffer() const noexcept { return target ? target->framebuffer : 0; }

    // Flush before calling; binding and default-view changes do not allocate.
    void bind_target(RenderTextureState* next) noexcept {
        sprite_state.reset();
        const auto previous_size = target_size();
        target = next;
        // A freshly allocated or previously sampled render texture may still
        // be on unit 0. WebGL checks every active sampler, even when the
        // first untextured mesh skips the lookup in the fragment shader.
        if (target) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, target_framebuffer());
        const Size size = target_size();
        if (pipeline_3d && size != previous_size) glViewport(0, 0, size.width, size.height);
        if (!custom_view) {
            view = {0, 0, static_cast<float>(size.width), static_cast<float>(size.height)};
        }
    }

    void clear_current(Color color) noexcept {
        sprite_state.reset();
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        constexpr float channel = 1.0f / 255.0f;
        const float rgb_scale = channel * (target ? color.a * channel : 1.0f);
        glClearColor(color.r * rgb_scale, color.g * rgb_scale, color.b * rgb_scale, color.a * channel);
        GLbitfield buffers = GL_COLOR_BUFFER_BIT;
        if (target_has_depth()) {
            glDepthMask(GL_TRUE);
            glClearDepthf(1.0f);
            buffers |= GL_DEPTH_BUFFER_BIT;
        }
        glClear(buffers);
        // 3D draw always enables writes; 2D never writes depth.
        glDepthMask(depth_writable() ? GL_TRUE : GL_FALSE);
    }

    ~Device() {
        assert(!video_initialized || SDL_IsMainThread());
        // Partially initialized Devices use the same cleanup path on failure.
        if (context && SDL_GL_MakeCurrent(window, context)) {
            glDeleteBuffers(1, &instance_buffer);
            glDeleteVertexArrays(1, &vao);
            glDeleteVertexArrays(1, &solid_vao);
            glDeleteProgram(program);
        }
        if (context) {
            SDL_GL_DestroyContext(context);
        }
        if (window) {
            SDL_DestroyWindow(window);
        }
        if (video_initialized) {
            // Match our reference only; do not shut down application-owned SDL subsystems.
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }

    void make_current() {
        assert(SDL_IsMainThread());
        if (SDL_GL_GetCurrentContext() != context && !SDL_GL_MakeCurrent(window, context)) {
            sdl_error("activating graphics context");
        }
    }

    void require_frame() const {
        assert(SDL_IsMainThread());
        if (!frame_active) {
            throw std::logic_error("draw/read/end requires an active frame");
        }
    }

    void refresh_framebuffer() {
        framebuffer = platform::framebuffer_size(window);
    }

    void initialize(const WindowOptions& options) {
        if (!options.title || options.size.width <= 0 || options.size.height <= 0 ||
            options.batch_capacity == 0 || options.batch_capacity > 1024 * 1024) {
            throw std::invalid_argument("invalid window options or batch capacity (allowed: 1..1048576)");
        }
        // Allocate once, without zero-filling data that submit() will overwrite.
        capacity = options.batch_capacity;
        instances = std::make_unique_for_overwrite<std::byte[]>(capacity * sizeof(Instance));

        platform::prepare_video();
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            sdl_error("initializing SDL video");
        }
        video_initialized = true;
        require_main_thread();
        const auto attribute = [](SDL_GLAttr name, int value) {
            if (!SDL_GL_SetAttribute(name, value)) {
                sdl_error("setting graphics context attribute");
            }
        };
        attribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        attribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        attribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        attribute(SDL_GL_CONTEXT_FLAGS, 0);
        attribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
        attribute(SDL_GL_RED_SIZE, 8);
        attribute(SDL_GL_GREEN_SIZE, 8);
        attribute(SDL_GL_BLUE_SIZE, 8);
        attribute(SDL_GL_ALPHA_SIZE, 8);
        depth_enabled = options.depth_buffer;
        attribute(SDL_GL_DEPTH_SIZE, depth_enabled ? 24 : 0);
        attribute(SDL_GL_STENCIL_SIZE, 0);
        attribute(SDL_GL_DOUBLEBUFFER, 1);
        attribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        attribute(SDL_GL_MULTISAMPLESAMPLES, 0);

        SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        if (options.resizable) flags |= SDL_WINDOW_RESIZABLE;
        if (options.hidden) flags |= SDL_WINDOW_HIDDEN;
        window = SDL_CreateWindow(options.title, options.size.width, options.size.height, flags);
        if (!window) sdl_error("creating window");
        context = SDL_GL_CreateContext(window);
        if (!context) sdl_error("creating OpenGL ES 3 context");

        version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        gpu = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        GLint major = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        if (!version || !gpu || !SDL_strstr(version, "OpenGL ES") || major < 3) {
            throw std::runtime_error("an OpenGL ES 3.0 or newer context is required");
        }
        if (depth_enabled) {
            GLint depth_bits = 0;
            glGetIntegerv(GL_DEPTH_BITS, &depth_bits);
            if (depth_bits < 16) throw std::runtime_error("a depth buffer is required for 3D rendering");
        }
        vsync = platform::set_vsync(options.vsync);
        refresh_framebuffer();
        view = {0, 0, static_cast<float>(framebuffer.width), static_cast<float>(framebuffer.height)};
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);

        program = create_program();
        view_uniform = glGetUniformLocation(program, "view_transform");
        image_kind_uniform = glGetUniformLocation(program, "image_kind");
        output_premultiplied_uniform = glGetUniformLocation(program, "output_premultiplied");
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "image"), 0);

        glGenBuffers(1, &instance_buffer);
        glBindBuffer(GL_ARRAY_BUFFER, instance_buffer);
        const auto configure_batch = [](GLuint& array, GLsizei stride) {
            glGenVertexArrays(1, &array);
            glBindVertexArray(array);
            const auto attribute_pointer = [stride](GLuint index, GLint components, GLenum type,
                                                    GLboolean normalized, std::size_t offset) {
                glEnableVertexAttribArray(index);
                glVertexAttribPointer(index, components, type, normalized, stride,
                                      reinterpret_cast<const void*>(offset));
                glVertexAttribDivisor(index, 1);
            };
            attribute_pointer(0, 2, GL_FLOAT, GL_FALSE, offsetof(Instance, axis_x));
            attribute_pointer(1, 2, GL_FLOAT, GL_FALSE, offsetof(Instance, axis_y));
            attribute_pointer(2, 2, GL_FLOAT, GL_FALSE, offsetof(Instance, translation));
            if (stride == sizeof(Instance)) attribute_pointer(3, 4, GL_FLOAT, GL_FALSE, offsetof(Instance, uv));
            attribute_pointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Instance, tint));
        };
        configure_batch(vao, sizeof(Instance));
        configure_batch(solid_vao, solid_stride);

        check_gl("initializing renderer");
    }

    void apply_clip() const noexcept {
        if (!clip) {
            glDisable(GL_SCISSOR_TEST);
            return;
        }
        // Widen before addition so even extreme user coordinates cannot overflow.
        const Size size = target_size();
        const auto left = std::clamp<std::int64_t>(clip->x, 0, size.width);
        const auto top = std::clamp<std::int64_t>(clip->y, 0, size.height);
        const auto right = std::clamp<std::int64_t>(static_cast<std::int64_t>(clip->x) + clip->width,
                                                   left, size.width);
        const auto bottom = std::clamp<std::int64_t>(static_cast<std::int64_t>(clip->y) + clip->height,
                                                    top, size.height);
        glEnable(GL_SCISSOR_TEST);
        glScissor(static_cast<GLint>(left), size.height - static_cast<GLint>(bottom),
                  static_cast<GLsizei>(right - left), static_cast<GLsizei>(bottom - top));
    }

    void begin_sprite_pass() const noexcept {
        glUseProgram(program);
        glBindBuffer(GL_ARRAY_BUFFER, instance_buffer);
        glActiveTexture(GL_TEXTURE0);
        const Size size = target_size();
        glViewport(0, 0, size.width, size.height);
        glUniform1i(output_premultiplied_uniform, (target || blend != Blend::opaque) ? 1 : 0);
        const float sx = 2.0f / view.width;
        const float sy = -2.0f / view.height;
        glUniform4f(view_uniform, sx, sy, -1.0f - view.x * sx, 1.0f - view.y * sy);
        apply_clip();
        if (blend == Blend::opaque) {
            glDisable(GL_BLEND);
        } else {
            glEnable(GL_BLEND);
            glBlendEquation(GL_FUNC_ADD);
            const GLenum dst = blend == Blend::alpha ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE;
            glBlendFuncSeparate(GL_ONE, dst, GL_ONE, dst);
        }
    }

    // Caller has made this Device's context current. This path cannot allocate
    // C++ storage or throw, including when called by Texture's destructor.
    void flush_current() noexcept {
        if (count == 0) return;

        if (pipeline_3d) {
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glDisable(GL_CULL_FACE);
            pipeline_3d = false;
            sprite_state.reset();
        }
        const bool solid = batch_texture == 0;
        if (!sprite_state) begin_sprite_pass();
        if (sprite_state != batch_kind) {
            glBindVertexArray(solid ? solid_vao : vao);
            glUniform1i(image_kind_uniform, static_cast<GLint>(batch_kind));
            sprite_state = batch_kind;
        }
        // Creation and updates can bind a texture between draws.
        glBindTexture(GL_TEXTURE_2D, batch_texture);

        // Replace the store and upload in one call. Small HUD batches only
        // request the bytes in use, even with a large configured capacity.
        const auto bytes = count * (solid ? solid_stride : sizeof(Instance));
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), instances.get(), GL_STREAM_DRAW);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, triangles ? 3 : 4, static_cast<GLsizei>(count));
        ++frame_stats.draw_calls;
        frame_stats.rendered += count;
        frame_stats.uploaded_bytes += bytes;
        count = 0;
    }

    void flush() {
        if (count != 0) {
            make_current();
            flush_current();
        }
    }

    void submit(const Texture* texture, Rect uv, Rect destination, Color tint, const DrawOptions& options) {
        require_frame();
        if (target && texture == &target->image) {
            throw std::logic_error("cannot sample the active render texture; switch targets first");
        }
        const Vec2 end = validate_rect(destination);
        if (!std::isfinite(options.rotation) || !std::isfinite(options.origin.x) ||
            !std::isfinite(options.origin.y)) {
            throw std::invalid_argument("rotation and origin must be finite");
        }
        ++frame_stats.submitted;
        if (destination.width == 0 || destination.height == 0 ||
            (tint.a == 0 && blend != Blend::opaque)) {
            ++frame_stats.culled;
            return;
        }

        Instance instance{{destination.width, 0}, {0, destination.height},
                          {destination.x, destination.y},
                          {tint.r, tint.g, tint.b, tint.a},
                          {uv.x, uv.y, uv.width, uv.height}};
        float left = destination.x;
        float top = destination.y;
        float right = end.x;
        float bottom = end.y;
        if (options.rotation != 0) {
            const float cosine = std::cos(options.rotation);
            const float sine = std::sin(options.rotation);
            instance.axis_x = {cosine * destination.width, sine * destination.width};
            instance.axis_y = {-sine * destination.height, cosine * destination.height};
            instance.translation = {
                destination.x + options.origin.x * destination.width -
                    options.origin.x * instance.axis_x.x - options.origin.y * instance.axis_y.x,
                destination.y + options.origin.y * destination.height -
                    options.origin.x * instance.axis_x.y - options.origin.y * instance.axis_y.y};
            left = instance.translation.x + std::min(0.0f, instance.axis_x.x) + std::min(0.0f, instance.axis_y.x);
            top = instance.translation.y + std::min(0.0f, instance.axis_x.y) + std::min(0.0f, instance.axis_y.y);
            right = instance.translation.x + std::max(0.0f, instance.axis_x.x) + std::max(0.0f, instance.axis_y.x);
            bottom = instance.translation.y + std::max(0.0f, instance.axis_x.y) + std::max(0.0f, instance.axis_y.y);
            if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom)) {
                throw std::invalid_argument("transformed rectangle overflow");
            }
        }
        // Cull before uploading or changing the batch's texture.
        if (right <= view.x || bottom <= view.y || left >= view.x + view.width || top >= view.y + view.height) {
            ++frame_stats.culled;
            return;
        }
        append(instance, texture, options, false);
    }

    void append(Instance& instance, const Texture* texture, const DrawOptions& options, bool triangle) {
        if (count == capacity || (count != 0 && ((texture && batch_texture != texture->id_) || triangle != triangles))) {
            flush();
        }
        if (count == 0) {
            batch_texture = texture ? texture->id_ : 0;
            triangles = triangle;
            batch_kind = !texture ? ImageKind::solid :
                         texture->render_texture_ ? ImageKind::premultiplied :
                         texture->format_ == TextureFormat::mask8 ? ImageKind::mask : ImageKind::straight;
        }
        if (batch_texture == 0) {
            std::memcpy(instances.get() + count * solid_stride, &instance, solid_stride);
        } else {
            // Text and label backgrounds can alternate without flushing.
            // Pure fills retain their compact stride and painter order.
            if (!texture) instance.uv.x = -1.0f;
            if (options.flip_x) {
                instance.uv.x += instance.uv.width;
                instance.uv.width = -instance.uv.width;
            }
            if (options.flip_y) {
                instance.uv.y += instance.uv.height;
                instance.uv.height = -instance.uv.height;
            }
            std::memcpy(instances.get() + count * sizeof(Instance), &instance, sizeof(Instance));
        }
        ++count;
    }
};

RenderTextureState::~RenderTextureState() {
    if (!image) return;
    const auto& device = image.device_;
    if (RenderAccess::make_current_noexcept(device)) {
        // A target can be moved or destroyed while active. Moving preserves
        // this stable state address; destruction submits work before detaching.
        if (device->target == this || device->batch_texture == image.id_) device->flush_current();
        if (device->target == this) device->bind_target(nullptr);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteRenderbuffers(1, &depth);
    }
}

std::shared_ptr<Device> RenderAccess::device(Renderer& renderer) { return renderer.device_; }
void RenderAccess::make_current(const std::shared_ptr<Device>& device) {
    require_main_thread();
    device->make_current();
    // A mesh upload can replace both the VAO and the vertex buffer.
    device->sprite_state.reset();
}
bool RenderAccess::make_current_noexcept(const std::shared_ptr<Device>& device) noexcept {
    assert(SDL_IsMainThread());
    return SDL_GL_GetCurrentContext() == device->context || SDL_GL_MakeCurrent(device->window, device->context);
}
void RenderAccess::prepare_3d(const std::shared_ptr<Device>& device, bool visible, bool cull, bool mirrored, Blend blend) {
    device->require_frame();
    if (!device->target_has_depth()) throw std::logic_error("3D drawing requires a target with depth_buffer=true");
    if (!visible) return;
    device->make_current();
    device->flush_current(); // Preserve earlier 2D draws before switching pipelines.
    if (!device->pipeline_3d) {
        device->mesh_program = 0; // A sprite pass or a new frame may have replaced it.
        const auto size = device->target_size();
        glViewport(0, 0, size.width, size.height);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        // Both begin() and the 2D pipeline disable face culling.
        device->culling = false;
    }
    if (!device->pipeline_3d || device->mesh_blend != blend) set_mesh_blend(device, blend);
    if (device->culling != cull) {
        if (cull) glEnable(GL_CULL_FACE);
        else glDisable(GL_CULL_FACE);
        device->culling = cull;
    }
    if (cull && device->clockwise != mirrored) {
        glFrontFace(mirrored ? GL_CW : GL_CCW);
        device->clockwise = mirrored;
    }
}
void RenderAccess::use_mesh_program(const std::shared_ptr<Device>& device, unsigned int program) {
    if (device->mesh_program == program) return;
    glUseProgram(program);
    device->mesh_program = program;
}
void RenderAccess::set_mesh_blend(const std::shared_ptr<Device>& device, Blend blend) {
    if (blend == Blend::opaque) {
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    } else {
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);
        glBlendEquation(GL_FUNC_ADD);
        const GLenum dst = blend == Blend::alpha ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE;
        glBlendFuncSeparate(GL_SRC_ALPHA, dst, GL_ONE, dst);
    }
    device->mesh_blend = blend;
    device->pipeline_3d = true;
}
void RenderAccess::record_triangles(const std::shared_ptr<Device>& device, std::size_t count) noexcept {
    ++device->frame_stats.draw_calls;
    device->frame_stats.triangles += count;
}
unsigned int RenderAccess::compile_program(const char* vertex, const char* fragment) {
    return create_program(vertex, fragment);
}

} // namespace detail

Texture::Texture(std::shared_ptr<detail::Device> device, unsigned int id, Size size, TextureFormat format) noexcept
    : device_(std::move(device)), id_(id), size_(size),
      inverse_size_{1.0f / static_cast<float>(size.width), 1.0f / static_cast<float>(size.height)}, format_(format) {}

Texture::~Texture() { release(); }

Texture::Texture(Texture&& other) noexcept
    : device_(std::move(other.device_)), id_(std::exchange(other.id_, 0)),
      size_(std::exchange(other.size_, {})), inverse_size_(std::exchange(other.inverse_size_, {})),
      format_(std::exchange(other.format_, TextureFormat::rgba8)),
      render_texture_(std::exchange(other.render_texture_, false)) {}

Texture& Texture::operator=(Texture&& other) noexcept {
    if (this != &other) {
        release();
        device_ = std::move(other.device_);
        id_ = std::exchange(other.id_, 0);
        size_ = std::exchange(other.size_, {});
        inverse_size_ = std::exchange(other.inverse_size_, {});
        format_ = std::exchange(other.format_, TextureFormat::rgba8);
        render_texture_ = std::exchange(other.render_texture_, false);
    }
    return *this;
}

void Texture::release() noexcept {
    if (!id_) return;
    assert(SDL_IsMainThread());
    if (SDL_GL_GetCurrentContext() == device_->context ||
        SDL_GL_MakeCurrent(device_->window, device_->context)) {
        if (device_->batch_texture == id_) {
            // Draws copy the texture name rather than retaining a Texture pointer.
            // Submit those draws before the GL name can be deleted or reused.
            device_->flush_current();
        }
        glDeleteTextures(1, &id_);
    }
    id_ = 0;
    device_.reset();
}

void Texture::update(PixelRect region, std::span<const Color> pixels) {
    update_data(region, pixels.data(), pixels.size(), TextureFormat::rgba8);
}

void Texture::update_mask(PixelRect region, std::span<const std::uint8_t> coverage) {
    update_data(region, coverage.data(), coverage.size(), TextureFormat::mask8);
}

void Texture::update_data(PixelRect region, const void* data, std::size_t count, TextureFormat format) {
    require_main_thread();
    if (!id_) throw std::logic_error("cannot update an empty texture");
    if (format != format_) throw std::invalid_argument("texture update format does not match its storage");
    if (region.x < 0 || region.y < 0 || region.width <= 0 || region.height <= 0 ||
        static_cast<std::int64_t>(region.x) + region.width > size_.width ||
        static_cast<std::int64_t>(region.y) + region.height > size_.height ||
        count != pixel_count({region.width, region.height})) {
        throw std::invalid_argument("texture update must fit and contain exactly width * height pixels");
    }
    device_->make_current();
    if (device_->batch_texture == id_) device_->flush_current();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, id_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, region.x, region.y, region.width, region.height,
                    format == TextureFormat::mask8 ? GL_RED : GL_RGBA, GL_UNSIGNED_BYTE, data);
    check_gl("updating texture");
}

void Texture::set_filter(Filter filter) {
    require_main_thread();
    if (!id_) throw std::logic_error("cannot filter an empty texture");
    if (filter != Filter::nearest && filter != Filter::linear) {
        throw std::invalid_argument("unknown texture filter");
    }
    device_->make_current();
    if (device_->batch_texture == id_) device_->flush_current();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, id_);
    set_texture_filter(filter);
    if (render_texture_) glBindTexture(GL_TEXTURE_2D, 0);
}

Renderer::Renderer(const WindowOptions& options) {
    // SDLActivity starts SDL_main on a dedicated thread. SDL records that
    // thread when video starts. Later renderers must use the same one.
    if (SDL_WasInit(SDL_INIT_VIDEO)) require_main_thread();
    device_ = std::make_shared<detail::Device>();
    device_->initialize(options);
}

Renderer::~Renderer() {
    assert(SDL_IsMainThread());
    // An unfinished frame is abandoned, not presented from a destructor.
    device_->count = 0;
    device_->frame_active = false;
    if (device_->target && detail::RenderAccess::make_current_noexcept(device_)) device_->bind_target(nullptr);
}

bool Renderer::poll_event(SDL_Event& event) {
    require_main_thread();
    return SDL_PollEvent(&event);
}

std::uint32_t Renderer::window_id() const noexcept { return SDL_GetWindowID(device_->window); }
Size Renderer::framebuffer_size() const noexcept { return device_->framebuffer; }
Size Renderer::target_size() const noexcept { return device_->target_size(); }
bool Renderer::vsync_enabled() const noexcept { return device_->vsync; }
const char* Renderer::gpu_name() const noexcept { return device_->gpu; }
const char* Renderer::graphics_version() const noexcept { return device_->version; }
const FrameStats& Renderer::stats() const noexcept { return device_->frame_stats; }
std::size_t Renderer::staging_bytes() const noexcept { return device_->capacity * sizeof(Instance); }

Texture Renderer::create_texture(Size size, std::span<const Color> pixels, Filter filter) {
    return create_texture_data(size, pixels.data(), pixels.size(), filter, TextureFormat::rgba8);
}

Texture Renderer::create_mask_texture(Size size, std::span<const std::uint8_t> coverage, Filter filter) {
    return create_texture_data(size, coverage.data(), coverage.size(), filter, TextureFormat::mask8);
}

Texture Renderer::create_texture_data(Size size, const void* data, std::size_t count,
                                      Filter filter, TextureFormat format) {
    require_main_thread();
    if (count != pixel_count(size) || size.width > device_->max_texture_size ||
        size.height > device_->max_texture_size || (filter != Filter::nearest && filter != Filter::linear)) {
        throw std::invalid_argument("invalid texture size, pixel count, or filter");
    }
    device_->make_current();
    GLuint id = 0;
    glGenTextures(1, &id);
    try {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        const bool mask = format == TextureFormat::mask8;
        glTexImage2D(GL_TEXTURE_2D, 0, mask ? GL_R8 : GL_RGBA8, size.width, size.height, 0,
                     mask ? GL_RED : GL_RGBA, GL_UNSIGNED_BYTE, data);
        set_texture_filter(filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        check_gl("creating texture");
    } catch (...) {
        glDeleteTextures(1, &id);
        throw;
    }
    return Texture(device_, id, size, format);
}

void Renderer::begin(Color color) { begin_target(nullptr, color); }

void Renderer::begin(RenderTexture& target, Color color) {
    if (!target.state_ || target.state_->image.device_ != device_) {
        throw std::invalid_argument("render texture is empty or belongs to another renderer");
    }
    begin_target(target.state_.get(), color);
}

void Renderer::begin_target(detail::RenderTextureState* target, Color color) {
    require_main_thread();
    if (device_->frame_active) throw std::logic_error("cannot begin a frame twice");
    device_->make_current();
    device_->refresh_framebuffer();
    device_->bind_target(target);
    device_->frame_stats = {};
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER);
    device_->pipeline_3d = false;
    device_->clear_current(color);
    device_->frame_active = true;
}

void Renderer::set_target(RenderTexture& target) {
    device_->require_frame();
    if (!target.state_ || target.state_->image.device_ != device_) {
        throw std::invalid_argument("render texture is empty or belongs to another renderer");
    }
    if (device_->target == target.state_.get()) return;
    device_->make_current();
    device_->flush_current();
    device_->bind_target(target.state_.get());
}

void Renderer::reset_target() {
    device_->require_frame();
    if (!device_->target) return;
    device_->make_current();
    device_->flush_current();
    device_->bind_target(nullptr);
}

void Renderer::clear(Color color) {
    device_->require_frame();
    device_->make_current();
    device_->flush_current();
    device_->clear_current(color);
}

void Renderer::clear_depth() {
    device_->require_frame();
    if (!device_->target_has_depth()) return;
    device_->make_current();
    device_->flush_current();
    device_->sprite_state.reset();
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearDepthf(1.0f);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDepthMask(device_->depth_writable() ? GL_TRUE : GL_FALSE);
}

void Renderer::end() {
    device_->require_frame();
    device_->make_current();
    device_->flush_current();
    const bool present = device_->target == nullptr;
    if (!present) {
        device_->bind_target(nullptr);
    } else if (device_->depth_enabled) {
        // Presentation only needs color. A tile GPU can drop window depth
        // on-chip. Offscreen targets may be used again, so leave them intact.
        constexpr GLenum attachment = GL_DEPTH;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attachment);
    }
    device_->frame_active = false;
    if (present && !SDL_GL_SwapWindow(device_->window)) sdl_error("presenting frame");
}

void Renderer::flush() {
    device_->require_frame();
    device_->flush();
}

void Renderer::draw(const Texture& texture, Rect destination, const DrawOptions& options) {
    if (texture.device_.get() != device_.get() || !texture) {
        throw std::invalid_argument("texture is empty or belongs to another renderer");
    }
    const Rect uv = texture.render_texture_ ? Rect{0, 1, 1, -1} : Rect{0, 0, 1, 1};
    device_->submit(&texture, uv, destination, options.tint, options);
}

void Renderer::draw_region(const Texture& texture, Rect source, Rect destination, const DrawOptions& options) {
    if (texture.device_.get() != device_.get() || !texture) {
        throw std::invalid_argument("texture is empty or belongs to another renderer");
    }
    const auto end = validate_rect(source, false);
    if (source.x < 0 || source.y < 0 || end.x > static_cast<float>(texture.size_.width) ||
        end.y > static_cast<float>(texture.size_.height)) {
        throw std::invalid_argument("source rectangle must fit inside the texture");
    }
    const Vec2 inverse = texture.inverse_size_;
    Rect uv{source.x * inverse.x, source.y * inverse.y,
            source.width * inverse.x, source.height * inverse.y};
    if (texture.render_texture_) {
        uv.y = 1.0f - uv.y;
        uv.height = -uv.height;
    }
    device_->submit(&texture, uv, destination, options.tint, options);
}

void Renderer::fill_rect(Rect destination, Color color, const DrawOptions& options) {
    device_->submit(nullptr, {}, destination, color, options);
}

void Renderer::fill_triangle(Vec2 a, Vec2 b, Vec2 c, Color color) {
    device_->require_frame();
    // The first three vertices of the quad strip are (0,0), (1,0), (0,1).
    Instance instance{{b.x-a.x, b.y-a.y}, {c.x-a.x, c.y-a.y}, {a.x, a.y},
                      {color.r, color.g, color.b, color.a}, {}};
    if (!std::isfinite(instance.axis_x.x) || !std::isfinite(instance.axis_x.y) ||
        !std::isfinite(instance.axis_y.x) || !std::isfinite(instance.axis_y.y)) {
        throw std::invalid_argument("triangle must have finite coordinates and edges");
    }
    ++device_->frame_stats.submitted;
    const auto& view = device_->view;
    if ((color.a == 0 && device_->blend != Blend::opaque) ||
        std::max({a.x,b.x,c.x}) <= view.x || std::min({a.x,b.x,c.x}) >= view.x + view.width ||
        std::max({a.y,b.y,c.y}) <= view.y || std::min({a.y,b.y,c.y}) >= view.y + view.height) {
        ++device_->frame_stats.culled;
        return;
    }
    device_->append(instance, nullptr, {}, true);
}

void Renderer::set_view(Rect world) {
    require_main_thread();
    validate_rect(world, false);
    if (!std::isfinite(2.0f / world.width) || !std::isfinite(2.0f / world.height) ||
        !std::isfinite(world.x * (2.0f / world.width)) || !std::isfinite(world.y * (2.0f / world.height))) {
        throw std::invalid_argument("view transform overflow");
    }
    if (device_->view != world) {
        device_->flush();
        device_->sprite_state.reset();
        device_->view = world;
    }
    device_->custom_view = true;
}

void Renderer::reset_view() {
    require_main_thread();
    const Size size = device_->target_size();
    const Rect world{0, 0, static_cast<float>(size.width), static_cast<float>(size.height)};
    if (device_->view != world) {
        device_->flush();
        device_->sprite_state.reset();
        device_->view = world;
    }
    device_->custom_view = false;
}

void Renderer::set_clip(std::optional<PixelRect> clip) {
    require_main_thread();
    if (clip && (clip->width < 0 || clip->height < 0)) {
        throw std::invalid_argument("clip dimensions must be nonnegative");
    }
    if (device_->clip != clip) {
        device_->flush();
        device_->sprite_state.reset();
        device_->clip = clip;
    }
}

void Renderer::set_blend(Blend blend) {
    require_main_thread();
    if (blend != Blend::alpha && blend != Blend::opaque && blend != Blend::additive) {
        throw std::invalid_argument("unknown blend mode");
    }
    if (blend != device_->blend) {
        device_->flush();
        device_->sprite_state.reset();
        device_->blend = blend;
    }
}

namespace {
void read_image(Size size, std::span<Color> destination, bool premultiplied) {
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glReadPixels(0, 0, size.width, size.height, GL_RGBA, GL_UNSIGNED_BYTE, destination.data());
    check_gl("reading framebuffer");
    const auto width = static_cast<std::size_t>(size.width);
    const auto height = static_cast<std::size_t>(size.height);
    // Convert GL's origin in place; no temporary image allocation.
    for (std::size_t row = 0; row < height / 2; ++row) {
        const auto top = destination.subspan(row * width, width);
        const auto bottom = destination.subspan((height - row - 1) * width, width);
        std::ranges::swap_ranges(top, bottom);
    }
    if (premultiplied) {
        for (Color& pixel : destination) {
            if (pixel.a == 255) continue;
            const auto straight = [alpha = pixel.a](std::uint8_t value) -> std::uint8_t {
                return alpha == 0 ? 0 : static_cast<std::uint8_t>(std::min(255u,
                    (static_cast<unsigned>(value) * 255u + alpha / 2u) / alpha));
            };
            pixel.r = straight(pixel.r);
            pixel.g = straight(pixel.g);
            pixel.b = straight(pixel.b);
        }
    }
}
}

void Renderer::read_pixels(std::span<Color> destination) {
    device_->require_frame();
    const Size size = device_->target_size();
    if (destination.size() != pixel_count(size)) {
        throw std::invalid_argument("readback needs exactly target width * height pixels");
    }
    device_->make_current();
    device_->flush_current();
    read_image(size, destination, device_->target != nullptr);
}

RenderTexture::RenderTexture() noexcept = default;
RenderTexture::~RenderTexture() = default;
RenderTexture::RenderTexture(RenderTexture&&) noexcept = default;
RenderTexture& RenderTexture::operator=(RenderTexture&&) noexcept = default;
RenderTexture::RenderTexture(std::unique_ptr<detail::RenderTextureState> state) noexcept : state_(std::move(state)) {}
RenderTexture::operator bool() const noexcept { return state_ != nullptr; }
Size RenderTexture::size() const noexcept { return state_ ? state_->image.size() : Size{}; }
bool RenderTexture::has_depth() const noexcept { return state_ && state_->depth != 0; }
const Texture& RenderTexture::texture() const & {
    if (!state_) throw std::logic_error("render texture is empty");
    return state_->image;
}
void RenderTexture::set_filter(Filter filter) {
    if (!state_) throw std::logic_error("render texture is empty");
    state_->image.set_filter(filter);
}
void RenderTexture::read_pixels(std::span<Color> destination) const {
    require_main_thread();
    if (!state_) throw std::logic_error("render texture is empty");
    if (destination.size() != pixel_count(size())) {
        throw std::invalid_argument("readback needs exactly render texture width * height pixels");
    }
    const auto& device = state_->image.device_;
    device->make_current();
    device->flush_current();
    glBindFramebuffer(GL_FRAMEBUFFER, state_->framebuffer);
    try {
        read_image(size(), destination, true);
    } catch (...) {
        glBindFramebuffer(GL_FRAMEBUFFER, device->target_framebuffer());
        throw;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, device->target_framebuffer());
}

RenderTexture Renderer::create_render_texture(Size size, const RenderTextureOptions& options) {
    require_main_thread();
    (void)pixel_count(size);
    if (size.width > device_->max_texture_size || size.height > device_->max_texture_size ||
        (options.filter != Filter::nearest && options.filter != Filter::linear)) {
        throw std::invalid_argument("invalid render texture size or filter");
    }
    device_->make_current();
    GLint max_renderbuffer = 0;
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_renderbuffer);
    if (options.depth_buffer && (size.width > max_renderbuffer || size.height > max_renderbuffer)) {
        throw std::invalid_argument("depth attachment exceeds maximum renderbuffer size");
    }
    auto state = std::make_unique<detail::RenderTextureState>();
    GLuint image = 0;
    glGenTextures(1, &image);
    if (!image) {
        check_gl("allocating render texture name");
        throw std::runtime_error("allocating render texture name failed");
    }
    state->image = Texture(device_, image, size, TextureFormat::rgba8);
    state->image.render_texture_ = true;
    try {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, image);
        // Immutable ES 3.0 storage: allocate GPU memory without a CPU image.
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, size.width, size.height);
        set_texture_filter(options.filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &state->framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, state->framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
        if (options.depth_buffer) {
            glGenRenderbuffers(1, &state->depth);
            glBindRenderbuffer(GL_RENDERBUFFER, state->depth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size.width, size.height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, state->depth);
            glBindRenderbuffer(GL_RENDERBUFFER, 0);
        }
        check_gl("allocating render texture");
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            throw std::runtime_error("render texture framebuffer is incomplete");
        }
    } catch (...) {
        glBindFramebuffer(GL_FRAMEBUFFER, device_->target_framebuffer());
        throw;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, device_->target_framebuffer());
    return RenderTexture(std::move(state));
}

} // namespace simplegl
