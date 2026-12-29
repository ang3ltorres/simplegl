#pragma once

#include <SDL3/SDL_events.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace simplegl {

struct Vec2 {
    float x{};
    float y{};
    friend constexpr bool operator==(Vec2, Vec2) = default;
};

struct Size {
    int width{};
    int height{};
    friend constexpr bool operator==(Size, Size) = default;
};

// World rectangles use a top-left origin and positive width/height. Y grows down.
struct Rect {
    float x{};
    float y{};
    float width{};
    float height{};
    friend constexpr bool operator==(Rect, Rect) = default;
};

struct PixelRect {
    int x{};
    int y{};
    int width{};
    int height{};
    friend constexpr bool operator==(PixelRect, PixelRect) = default;
};

// Byte-sized channels reduce both staging memory and GPU upload bandwidth.
struct Color {
    std::uint8_t r{255};
    std::uint8_t g{255};
    std::uint8_t b{255};
    std::uint8_t a{255};
    friend constexpr bool operator==(Color, Color) = default;
};
static_assert(sizeof(Color) == 4);

enum class Filter { nearest, linear };
enum class TextureFormat { rgba8, mask8 };
enum class Blend { alpha, opaque, additive };

struct DrawOptions {
    Color tint{};
    float rotation{};          // Clockwise radians; zero avoids trigonometry.
    Vec2 origin{};             // Pivot relative to the rectangle: {0.5, 0.5} is its center.
    bool flip_x{};
    bool flip_y{};
};

struct WindowOptions {
    const char* title{"simplegl"};
    Size size{960, 540};       // Window size; rendering uses actual framebuffer pixels.
    std::size_t batch_capacity{4096};
    bool vsync{true};
    bool resizable{true};
    bool hidden{false};
    bool depth_buffer{false}; // Request 24-bit depth for 3D. 2D defaults remain depth-free.
};

struct FrameStats {
    std::uint64_t submitted{};
    std::uint64_t culled{};
    std::uint64_t rendered{};
    std::uint64_t draw_calls{};
    std::uint64_t uploaded_bytes{}; // Streamed 2D instance bytes; static mesh uploads are separate.
    std::uint64_t triangles{}; // 3D triangles submitted after frustum culling.
};

namespace detail { struct Device; struct RenderAccess; struct RenderTextureState; }

// Move-only GPU ownership. Textures may outlive their Renderer: the underlying
// context stays alive until its last resource is released. All use/destruction
// must occur on the main thread, as with Renderer.
class Texture final {
public:
    Texture() noexcept = default;
    ~Texture();
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept { return id_ != 0; }
    [[nodiscard]] Size size() const noexcept { return size_; }
    [[nodiscard]] TextureFormat format() const noexcept { return format_; }

    // Tightly packed, top-to-bottom RGBA8. No CPU pixel copy is retained.
    // Pending draws using this texture are submitted BEFORE modifying it.
    void update(PixelRect region, std::span<const Color> pixels);
    // Single-channel coverage: sampled as white RGB with this value as alpha.
    void update_mask(PixelRect region, std::span<const std::uint8_t> coverage);
    void set_filter(Filter filter);

private:
    friend class Renderer;
    friend class Renderer3D;
    friend class RenderTexture;
    friend struct detail::Device;
    friend struct detail::RenderTextureState;
    Texture(std::shared_ptr<detail::Device> device, unsigned int id, Size size, TextureFormat format) noexcept;
    void update_data(PixelRect region, const void* data, std::size_t count, TextureFormat format);
    void release() noexcept;

    std::shared_ptr<detail::Device> device_;
    unsigned int id_{};
    Size size_{};
    Vec2 inverse_size_{};
    TextureFormat format_{TextureFormat::rgba8};
    bool render_texture_{}; // Bottom-up GPU image with premultiplied alpha.
};

struct RenderTextureOptions {
    Filter filter{Filter::nearest};
    bool depth_buffer{false}; // Allocate a 24-bit depth attachment only when needed.
};

// Move-only offscreen GPU image, sharing its creating Renderer's context.
// No CPU copy is retained. May outlive Renderer; all use stays on the main thread.
class RenderTexture final {
public:
    RenderTexture() noexcept;
    ~RenderTexture();
    RenderTexture(const RenderTexture&) = delete;
    RenderTexture& operator=(const RenderTexture&) = delete;
    RenderTexture(RenderTexture&&) noexcept;
    RenderTexture& operator=(RenderTexture&&) noexcept;
    [[nodiscard]] explicit operator bool() const noexcept;
    [[nodiscard]] Size size() const noexcept;
    [[nodiscard]] bool has_depth() const noexcept;
    // Reference stays valid across drawing and moves of this RenderTexture.
    // Throws for an empty object. Do not keep the reference past its destruction.
    [[nodiscard]] const Texture& texture() const &;
    const Texture& texture() const && = delete;
    void set_filter(Filter filter);
    // Explicit GPU -> CPU readback, top-to-bottom RGBA8 (straight alpha).
    // Works outside a frame too; flushes pending draws and restores the target.
    void read_pixels(std::span<Color> destination) const;
private:
    friend class Renderer;
    explicit RenderTexture(std::unique_ptr<detail::RenderTextureState> state) noexcept;
    std::unique_ptr<detail::RenderTextureState> state_;
};

// Lightweight, copyable, non-owning drawable. Its Texture must outlive the
// Sprite and remain at the same address. Raw buffers/files/render textures all
// become ordinary Texture references; many sprites can share one texture.
class Sprite final {
public:
    Sprite() noexcept = default;
    explicit Sprite(const Texture& texture);
    Sprite(Texture&&) = delete;
    void set_texture(const Texture& texture, bool reset_region = true);
    void set_texture(Texture&&, bool = true) = delete;
    void set_region(std::optional<Rect> source_pixels);
    [[nodiscard]] const Texture* texture() const noexcept { return texture_; }
    [[nodiscard]] std::optional<Rect> region() const noexcept { return region_; }

    Vec2 position{};          // Unrotated top-left corner, in world units.
    Vec2 scale{1, 1};         // Negative components mirror the corresponding axis.
    Vec2 origin{};            // Normalized pivot: {0.5, 0.5} is the center.
    float rotation{};        // Clockwise radians.
    Color tint{};
    bool flip_x{};
    bool flip_y{};
private:
    const Texture* texture_{};
    std::optional<Rect> region_;
};

// OpenGL ES 3.0 or WebGL 2. Owns its SDL window and exclusive graphics state.
// Main-thread API. Do not issue raw GL commands into this context.
// Setup/resource failures throw std::runtime_error; invalid arguments and frame
// misuse throw std::invalid_argument and std::logic_error respectively.
class Renderer final {
public:
    explicit Renderer(const WindowOptions& options = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    // SDL's event queue is process-wide. Use window_id() to route window events
    // if your application owns more than one window.
    [[nodiscard]] bool poll_event(SDL_Event& event);
    [[nodiscard]] std::uint32_t window_id() const noexcept;
    [[nodiscard]] Size framebuffer_size() const noexcept;
    [[nodiscard]] Size target_size() const noexcept; // Active target; window outside a frame.
    [[nodiscard]] bool vsync_enabled() const noexcept;
    [[nodiscard]] const char* gpu_name() const noexcept;
    [[nodiscard]] const char* graphics_version() const noexcept;

    [[nodiscard]] Texture create_texture(Size size, std::span<const Color> pixels,
                                         Filter filter = Filter::nearest);
    // PNG, JPEG, BMP, TGA; decoded once, uploaded, then CPU storage released.
    [[nodiscard]] Texture load_texture(const char* path, Filter filter = Filter::nearest);
    [[nodiscard]] RenderTexture create_render_texture(Size size, const RenderTextureOptions& options = {});
    // GLES R8 storage: one GPU byte per texel, useful for glyphs and coverage masks.
    [[nodiscard]] Texture create_mask_texture(Size size, std::span<const std::uint8_t> coverage,
                                              Filter filter = Filter::linear);

    // A frame is begin -> draws/state changes -> end. begin clears the full
    // target; end flushes, and swaps only when the final target is the window.
    // Offscreen images start undefined: begin(target) clears them before use.
    void begin(Color clear = {0, 0, 0, 255});
    void begin(RenderTexture& target, Color clear = {0, 0, 0, 0});
    // Switching flushes previous draws and preserves existing image contents.
    // Default views track target size; custom view, clip and blend persist.
    // Sampling the active render texture is rejected (use two for ping-pong).
    void set_target(RenderTexture& target);
    void reset_target(); // Select window, without clearing.
    void clear(Color color = {0, 0, 0, 0}); // Entire active color/depth buffer, ignores clip.
    void clear_depth(); // Reset the active depth buffer while preserving color. Ignores clip.
    void end();
    void flush();

    void draw(const Texture& texture, Rect destination, const DrawOptions& options = {});
    void draw(const Sprite& sprite);
    void draw_region(const Texture& texture, Rect source_pixels, Rect destination,
                     const DrawOptions& options = {});
    // The explicit color replaces options.tint; rotation/origin still apply.
    void fill_rect(Rect destination, Color color, const DrawOptions& options = {});
    // Solid triangles use the same instanced transform and blend state as rectangles.
    void fill_triangle(Vec2 a, Vec2 b, Vec2 c, Color color);

    // State changes flush preceding draws, preserving transparent painter order.
    // View persists across frames; reset_view restores 1 world unit / target pixel.
    void set_view(Rect world);
    void reset_view();
    void set_clip(std::optional<PixelRect> clip); // Target pixels, top-left origin.
    void set_blend(Blend blend);

    [[nodiscard]] const FrameStats& stats() const noexcept;
    [[nodiscard]] std::size_t staging_bytes() const noexcept;

    // Diagnostic readback of the active target, top-to-bottom RGBA8. Offscreen
    // images convert to straight alpha; window channels are returned unchanged.
    // Flushes and synchronizes with the GPU; keep outside normal gameplay loops.
    void read_pixels(std::span<Color> destination);

private:
    friend struct detail::RenderAccess;
    void begin_target(detail::RenderTextureState* target, Color clear);
    Texture create_texture_data(Size size, const void* data, std::size_t count,
                                Filter filter, TextureFormat format);
    std::shared_ptr<detail::Device> device_;
};

} // namespace simplegl
