#include <simplegl/simplegl.hpp>
#if defined(SIMPLEGL_TEST_3D)
#include <simplegl/mesh3d.hpp>
#endif
#if defined(SIMPLEGL_TEST_TEXT)
#include <simplegl/font.hpp>
#endif

#include <SDL3/SDL.h>
#include <GLES3/gl3.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
std::atomic<bool> track_allocations{false};
std::atomic<std::size_t> allocation_count{0};

[[maybe_unused]] void count_allocation() noexcept {
    if (track_allocations.load(std::memory_order_relaxed)) {
        allocation_count.fetch_add(1, std::memory_order_relaxed);
    }
}
} // namespace

// Instrument application/library C++ allocations. malloc inside SDL/the driver
// and driver-managed GPU storage are deliberately outside this measurement.
// ASan provides its own allocation operators; validate allocation counts in the
// normal build and let the sanitizer own all allocation tracking in its build.
#if !defined(__SANITIZE_ADDRESS__)
void* operator new(std::size_t size) {
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        count_allocation();
        return memory;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
void* operator new(std::size_t size, std::align_val_t alignment) {
    void* memory = nullptr;
    // Some system libraries explicitly request sub-pointer alignment. POSIX
    // requires at least sizeof(void*), which also satisfies those requests.
    const auto requested = static_cast<std::size_t>(alignment);
    const auto supported = requested < sizeof(void*) ? sizeof(void*) : requested;
    if (posix_memalign(&memory, supported, size == 0 ? 1 : size) != 0) {
        throw std::bad_alloc();
    }
    count_allocation();
    return memory;
}
void* operator new[](std::size_t size, std::align_val_t alignment) {
    return ::operator new(size, alignment);
}
void operator delete(void* memory, std::align_val_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::align_val_t) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t, std::align_val_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t, std::align_val_t) noexcept { std::free(memory); }
#endif

namespace {
using namespace simplegl;
constexpr Color red{255, 0, 0, 255};
constexpr Color green{0, 255, 0, 255};
constexpr Color blue{0, 0, 255, 255};
constexpr Color black{0, 0, 0, 255};
constexpr Color white{};

void expect(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
}

template<class Exception, class Function>
void expect_throw(Function&& function, const char* description) {
    try {
        std::forward<Function>(function)();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error(description);
}

void near_color(Color actual, Color expected, const char* description, int tolerance = 1) {
    const auto near = [tolerance](int a, int b) { return std::abs(a - b) <= tolerance; };
    if (!near(actual.r, expected.r) || !near(actual.g, expected.g) ||
        !near(actual.b, expected.b) || !near(actual.a, expected.a)) {
        std::fprintf(stderr, "%s: actual (%u,%u,%u,%u), expected (%u,%u,%u,%u)\n", description,
                     actual.r, actual.g, actual.b, actual.a, expected.r, expected.g, expected.b, expected.a);
        throw std::runtime_error(description);
    }
}

struct Image {
    explicit Image(Renderer& renderer) : size(renderer.framebuffer_size()),
        pixels(static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height)) {}
    void read(Renderer& renderer) { renderer.read_pixels(pixels); }
    Color at(int x, int y) const {
        return pixels.at(static_cast<std::size_t>(y * size.width + x));
    }
    Size size;
    std::vector<Color> pixels;
};

WindowOptions test_options(std::size_t capacity = 4) {
    return {.title = "simplegl integration test", .size = {64, 64}, .batch_capacity = capacity,
            .vsync = false, .hidden = true};
}

void batching_and_pixels(Renderer& renderer) {
    Image image(renderer);
    expect(image.size.width == 64 && image.size.height == 64, "tests need a 64x64 framebuffer");
    renderer.begin(black);
    // Capacity four must split ten sprites into 4 + 4 + 2, with no lost draws.
    for (int index = 0; index < 10; ++index) {
        renderer.fill_rect({static_cast<float>(index * 6), 0, 5, 5}, red);
    }
    renderer.fill_rect({-20, -20, 5, 5}, green);
    renderer.fill_rect({10, 10, 0, 10}, green);
    renderer.fill_rect({10, 10, 10, 10}, {0, 255, 0, 0});
    renderer.fill_rect({64, 0, 10, 10}, green);
    image.read(renderer);
    expect(renderer.stats().submitted == 14, "submitted statistics");
    expect(renderer.stats().culled == 4, "offscreen/empty/transparent culling");
    expect(renderer.stats().rendered == 10, "visible sprite count");
    expect(renderer.stats().draw_calls == 3, "automatic batch overflow flushing");
    expect(renderer.stats().uploaded_bytes == 280, "28-byte solid instance upload");
    expect(renderer.staging_bytes() == 176, "bounded staging allocation");
    near_color(image.at(1, 1), red, "first sprite");
    near_color(image.at(55, 1), red, "sprite after two capacity boundaries");
    near_color(image.at(6, 10), black, "culled draw leaves clear color");
    renderer.end();

    renderer.begin(black);
    renderer.fill_rect({0, 0, 64, 64}, red);
    renderer.fill_triangle({0,0}, {32,0}, {0,32}, green);
    renderer.fill_triangle({32,32}, {64,32}, {32,64}, blue);
    renderer.fill_rect({0, 0, 4, 4}, white);
    image.read(renderer);
    near_color(image.at(8, 8), green, "triangle interior");
    near_color(image.at(29, 29), red, "triangle omits fourth strip vertex");
    near_color(image.at(34, 36), blue, "second triangle");
    near_color(image.at(1, 1), white, "rectangle after triangles");
    expect(renderer.stats().draw_calls == 3, "consecutive triangles batch together");
    renderer.end();
}

void textures_and_order(Renderer& renderer) {
    constexpr std::array<Color, 4> atlas{red, green, blue, white};
    auto texture = renderer.create_texture({2, 2}, atlas);
    constexpr std::array<Color, 1> solid_blue{blue};
    const auto second = renderer.create_texture({1, 1}, solid_blue);
    Image image(renderer);
    renderer.begin();
    renderer.draw(texture, {0, 0, 16, 16});
    renderer.draw_region(texture, {0, 0, 1, 1}, {16, 0, 8, 8});
    renderer.draw(texture, {24, 0, 16, 16}, {.flip_x = true, .flip_y = true});
    // Switching away and back must not reorder alpha-blended sprites.
    renderer.draw(second, {0, 20, 16, 16});
    renderer.draw_region(texture, {0, 0, 1, 1}, {0, 20, 16, 16}, {.tint = {255, 255, 255, 128}});
    image.read(renderer);
    near_color(image.at(2, 2), red, "atlas top-left");
    near_color(image.at(12, 2), green, "atlas top-right");
    near_color(image.at(2, 12), blue, "texture row orientation");
    near_color(image.at(20, 4), red, "source rectangle");
    near_color(image.at(26, 2), white, "both UV flips");
    near_color(image.at(36, 12), red, "flipped opposite corner");
    near_color(image.at(5, 25), {128, 0, 127, 255}, "painter order across texture switches");
    expect(renderer.stats().draw_calls == 3, "adjacent textures batch without sorting");
    expect(renderer.stats().uploaded_bytes == 5 * 44, "textured batches keep full UV precision");
    renderer.end();

    renderer.begin(black);
    renderer.draw(second, {0, 0, 32, 32});
    renderer.fill_rect({8, 8, 16, 16}, {255, 0, 0, 128}, {.flip_x = true});
    renderer.draw(second, {16, 8, 16, 16});
    renderer.fill_rect({32, 0, 16, 16}, green);
    image.read(renderer);
    expect(renderer.stats().draw_calls == 1, "interleaved fills keep the current texture batch");
    near_color(image.at(12, 12), {128, 0, 127, 255}, "solid over texture");
    near_color(image.at(20, 12), blue, "texture over solid");
    near_color(image.at(40, 12), green, "solid after texture");
    renderer.end();

    renderer.begin();
    renderer.draw(second, {0, 0, 8, 8});
    // Creating/binding another texture must not corrupt the pending texture binding.
    auto temporary = renderer.create_texture({1, 1}, std::span(atlas).first<1>());
    image.read(renderer);
    near_color(image.at(2, 2), blue, "texture creation during a pending batch");
    renderer.end();
}

void resource_mutation(Renderer& renderer) {
    constexpr std::array<Color, 1> red_pixel{red};
    constexpr std::array<Color, 1> green_pixel{green};
    auto texture = renderer.create_texture({1, 1}, red_pixel);
    Image image(renderer);
    renderer.begin();
    renderer.draw(texture, {0, 0, 8, 8});
    texture.update({0, 0, 1, 1}, green_pixel);
    renderer.draw(texture, {10, 0, 8, 8});
    image.read(renderer);
    near_color(image.at(2, 2), red, "update submits old texels first");
    near_color(image.at(12, 2), green, "update changes following draws");
    renderer.end();

    renderer.begin();
    {
        auto temporary = renderer.create_texture({1, 1}, red_pixel);
        renderer.draw(temporary, {0, 0, 8, 8});
        // Destruction must flush before deleting or reusing its GL name.
    }
    image.read(renderer);
    near_color(image.at(2, 2), red, "destroyed texture's queued draw remains valid");
    renderer.end();

    auto moved = std::move(texture);
    expect(!texture && moved && texture.size().width == 0, "move-only texture state");
    auto destination = renderer.create_texture({1, 1}, red_pixel);
    renderer.begin();
    renderer.draw(destination, {0, 0, 8, 8});
    destination = std::move(moved);
    renderer.draw(destination, {10, 0, 8, 8});
    image.read(renderer);
    near_color(image.at(2, 2), red, "move assignment flushes the replaced texture");
    near_color(image.at(12, 2), green, "moved texture still renders");
    renderer.end();

    constexpr std::array<Color, 2> black_white{black, white};
    auto filtered = renderer.create_texture({2, 1}, black_white);
    renderer.begin();
    renderer.draw(filtered, {0, 0, 16, 8});
    filtered.set_filter(Filter::linear);
    renderer.draw(filtered, {0, 10, 16, 8});
    image.read(renderer);
    near_color(image.at(7, 2), black, "filter change preserves earlier nearest draw");
    const auto interpolated = image.at(7, 12);
    expect(interpolated.r > 80 && interpolated.r < 160, "linear filtering interpolates");
    renderer.end();
}

void coverage_masks(Renderer& renderer) {
    constexpr std::array<std::uint8_t, 4> coverage{0, 64, 128, 255};
    auto mask = renderer.create_mask_texture({2, 2}, coverage, Filter::nearest);
    expect(mask.format() == TextureFormat::mask8, "single-channel texture format");
    Image image(renderer);
    renderer.begin({0, 0, 0, 0});
    renderer.draw(mask, {0, 0, 16, 16}, {.tint = {200, 100, 50, 255}});
    image.read(renderer);
    near_color(image.at(2, 2), {0, 0, 0, 0}, "zero coverage is transparent");
    near_color(image.at(12, 2), {50, 25, 13, 64}, "quarter coverage and tinted RGB");
    near_color(image.at(2, 12), {100, 50, 25, 128}, "half coverage and row orientation");
    near_color(image.at(12, 12), {200, 100, 50, 255}, "full coverage preserves the tint");
    renderer.end();

    // Opaque draws keep straight RGB even where glyph coverage is partial.
    renderer.begin({0, 0, 0, 0});
    renderer.set_blend(Blend::opaque);
    renderer.draw(mask, {0, 0, 16, 16}, {.tint = {200, 100, 50, 255}});
    renderer.fill_rect({0, 0, 4, 4}, white);
    image.read(renderer);
    near_color(image.at(2, 2), white, "solid geometry in a coverage batch");
    near_color(image.at(12, 2), {200, 100, 50, 64}, "straight mask without blending");
    renderer.set_blend(Blend::alpha);
    renderer.end();
    constexpr std::array<std::uint8_t, 1> full{255};
    constexpr std::array<std::uint8_t, 1> empty{0};
    auto single = renderer.create_mask_texture({1, 1}, full);
    renderer.begin({0, 0, 0, 0});
    renderer.draw(single, {0, 0, 8, 8});
    single.update_mask({0, 0, 1, 1}, empty);
    renderer.draw(single, {10, 0, 8, 8});
    image.read(renderer);
    near_color(image.at(2, 2), white, "mask update submits old coverage first");
    near_color(image.at(12, 2), {0, 0, 0, 0}, "updated zero coverage");
    renderer.end();
    expect_throw<std::invalid_argument>([&] {
        single.update({0, 0, 1, 1}, std::array<Color, 1>{white});
    }, "RGBA upload must not overwrite mask storage");
    expect_throw<std::invalid_argument>([&] {
        (void)renderer.create_mask_texture({2, 2}, full);
    }, "mask pixel count validation");
    auto moved = std::move(single);
    expect(moved.format() == TextureFormat::mask8 && !single, "mask format follows texture moves");
}

void state_and_transforms(Renderer& renderer) {
    Image image(renderer);
    renderer.begin({0, 0, 0, 0});
    renderer.fill_rect({0, 0, 64, 64}, blue);
    renderer.set_clip(PixelRect{8, 8, 8, 8});
    renderer.fill_rect({0, 0, 64, 64}, red);
    renderer.set_clip(std::nullopt);
    renderer.fill_rect({20, 0, 8, 8}, {0, 255, 0, 128});
    image.read(renderer);
    near_color(image.at(10, 10), red, "top-left clip coordinates");
    near_color(image.at(2, 2), blue, "clip preserves earlier draws");
    near_color(image.at(22, 2), {0, 128, 127, 255}, "straight alpha blending");
    renderer.end();

    renderer.begin({0, 0, 0, 0});
    renderer.fill_rect({0, 0, 8, 8}, {255, 0, 0, 128});
    renderer.set_blend(Blend::opaque);
    renderer.fill_rect({10, 0, 8, 8}, {25, 35, 45, 0});
    renderer.set_blend(Blend::additive);
    renderer.fill_rect({20, 0, 8, 8}, {100, 0, 0, 255});
    renderer.fill_rect({20, 0, 8, 8}, {0, 100, 0, 255});
    renderer.set_blend(Blend::alpha);
    image.read(renderer);
    near_color(image.at(2, 2), {128, 0, 0, 128}, "destination alpha is not squared");
    near_color(image.at(12, 2), {25, 35, 45, 0}, "opaque alpha-zero is not culled");
    near_color(image.at(22, 2), {100, 100, 0, 255}, "additive blending");
    renderer.end();

    renderer.begin();
    renderer.fill_rect({0, 0, 8, 8}, red);
    renderer.set_view({100, 100, 32, 32});
    renderer.fill_rect({116, 116, 8, 8}, green);
    renderer.fill_rect({0, 0, 8, 8}, blue);
    image.read(renderer);
    near_color(image.at(2, 2), red, "view change flushes preceding coordinates");
    near_color(image.at(36, 36), green, "camera translation and scale");
    expect(renderer.stats().culled == 1, "culling uses current world view");
    renderer.end();
    renderer.reset_view();

    renderer.begin();
    renderer.fill_rect({20, 20, 20, 10}, red,
                       {.rotation = std::numbers::pi_v<float> / 2, .origin = {0.5f, 0.5f}});
    // Rotating about the center produces a 10x20 rectangle centered at (30,25).
    renderer.fill_rect({-20, 40, 20, 8}, green,
                       {.rotation = std::numbers::pi_v<float>, .origin = {1, 0.5f}});
    image.read(renderer);
    near_color(image.at(30, 17), red, "rotation around center");
    near_color(image.at(21, 25), black, "rotated rectangle excludes old corner");
    near_color(image.at(10, 44), green, "rotated AABB enters view despite offscreen destination");
    renderer.end();

    renderer.set_clip(PixelRect{std::numeric_limits<int>::max(), 0, std::numeric_limits<int>::max(), 10});
    renderer.begin(blue); // Clear ignores a persisted clip.
    renderer.fill_rect({0, 0, 64, 64}, red);
    image.read(renderer);
    near_color(image.at(2, 2), blue, "overflow-safe empty clip and full clear");
    renderer.end();
    renderer.set_clip(std::nullopt);
}

void validation(Renderer& renderer) {
    expect_throw<std::logic_error>([&] { renderer.end(); }, "end without begin must fail");
    expect_throw<std::logic_error>([&] { renderer.fill_rect({0, 0, 1, 1}, red); }, "draw outside frame");
    constexpr std::array<Color, 1> pixel{red};
    expect_throw<std::invalid_argument>([&] { (void)renderer.create_texture({2, 2}, pixel); }, "short pixel span");
    expect_throw<std::invalid_argument>([&] { renderer.set_view({0, 0, 0, 20}); }, "zero camera extent");
    expect_throw<std::invalid_argument>([&] { renderer.set_view({0, 0, 1e-40f, 20}); }, "camera overflow");
    expect_throw<std::invalid_argument>([&] { renderer.set_clip(PixelRect{0, 0, -1, 2}); }, "negative clip");
    expect_throw<std::invalid_argument>([&] { renderer.set_blend(static_cast<Blend>(99)); }, "invalid blend");
    auto texture = renderer.create_texture({1, 1}, pixel);
    expect_throw<std::invalid_argument>([&] { texture.update({1, 0, 1, 1}, pixel); }, "out of range update");
    renderer.begin();
    expect_throw<std::logic_error>([&] { renderer.begin(); }, "double begin");
    expect_throw<std::invalid_argument>([&] { renderer.draw_region(texture, {1, 0, 1, 1}, {0, 0, 8, 8}); },
                                       "source outside texture");
    expect_throw<std::invalid_argument>([&] { renderer.fill_rect({0, 0, -1, 8}, red); }, "negative dimensions");
    expect_throw<std::invalid_argument>([&] {
        renderer.fill_rect({0, 0, 8, 8}, red, {.rotation = std::numeric_limits<float>::quiet_NaN()});
    }, "nonfinite rotation");
    expect_throw<std::invalid_argument>([&] { renderer.draw(Texture{}, {0, 0, 8, 8}); }, "empty texture");
    expect_throw<std::invalid_argument>([&] { renderer.read_pixels({}); }, "short readback span");
    renderer.end();
}

void independent_contexts_and_lifetimes(Renderer& first) {
    constexpr std::array<Color, 1> pixel{green};
    const auto first_texture = first.create_texture({1, 1}, pixel);
    Image image(first);
    {
        Renderer second(test_options());
        Image second_image(second);
        auto second_texture = second.create_texture({1, 1}, pixel);
        first.begin();
        first.draw(first_texture, {0, 0, 8, 8});
        second.begin(red);
        second.draw(second_texture, {0, 0, 8, 8});
        expect_throw<std::invalid_argument>([&] { second.draw(first_texture, {0, 0, 8, 8}); },
                                           "foreign context texture");
        image.read(first);
        near_color(image.at(2, 2), green, "first context reactivation");
        second_image.read(second);
        near_color(second_image.at(2, 2), green, "second context reactivation");
        near_color(second_image.at(20, 20), red, "independent clear buffers");
        first.end();
        second.end();
    }
    Texture survivor;
    {
        Renderer temporary(test_options());
        survivor = temporary.create_texture({1, 1}, pixel);
        temporary.begin();
        temporary.draw(survivor, {0, 0, 8, 8}); // Deliberately leave a frame unfinished.
    }
    survivor.update({0, 0, 1, 1}, pixel); // Context survives its renderer.
    survivor = Texture{};
    first.begin(blue);
    image.read(first);
    near_color(image.at(2, 2), blue, "original context after last survivor release");
    first.end();
}

void render_textures(Renderer& renderer) {
    renderer.reset_view();
    renderer.set_clip(std::nullopt);
    renderer.set_blend(Blend::alpha);
    auto canvas = renderer.create_render_texture({16, 8});
    expect(canvas && canvas.size() == Size{16, 8} && !canvas.has_depth(), "render texture shape and optional depth");
    renderer.begin(canvas);
    expect(renderer.target_size() == Size{16, 8} && renderer.framebuffer_size() == Size{64, 64}, "target and window sizes are independent");
    renderer.fill_rect({0, 0, 8, 4}, red);
    renderer.fill_rect({0, 4, 8, 4}, green);
    renderer.fill_rect({8, 0, 8, 8}, blue);
    expect_throw<std::logic_error>([&] { renderer.draw(canvas.texture(), {0, 0, 4, 4}); }, "reject render feedback");
    expect_throw<std::logic_error>([&] { renderer.draw_region(canvas.texture(), {0, 0, 4, 4}, {0, 0, 4, 4}); }, "reject region feedback");
    renderer.end();
    expect(renderer.target_size() == renderer.framebuffer_size(), "end restores window target");
    std::array<Color, 16 * 8> pixels;
    canvas.read_pixels(pixels); // Outside any frame.
    near_color(pixels[0], red, "offscreen top-left readback");
    near_color(pixels[6 * 16], green, "offscreen bottom-left readback");
    near_color(pixels[15], blue, "offscreen right edge readback");

    renderer.begin(black);
    renderer.draw(canvas.texture(), {0, 0, 32, 16});
    renderer.draw_region(canvas.texture(), {0, 0, 8, 4}, {32, 0, 16, 8});
    renderer.draw(canvas.texture(), {0, 20, 16, 8}, {.flip_y = true});
    Image image(renderer);
    image.read(renderer);
    near_color(image.at(2, 2), red, "render texture sampling orientation");
    near_color(image.at(2, 12), green, "scaled render texture bottom");
    near_color(image.at(28, 2), blue, "scaled render texture right");
    near_color(image.at(38, 2), red, "render texture region uses top-left pixels");
    near_color(image.at(2, 21), green, "render texture explicit vertical flip");
    near_color(image.at(2, 26), red, "render texture flipped bottom");
    renderer.end();

    auto copy = renderer.create_render_texture({16, 8});
    renderer.begin(copy);
    renderer.draw(canvas.texture(), {0, 0, 16, 8});
    renderer.end();
    copy.read_pixels(pixels);
    near_color(pixels[0], red, "offscreen to offscreen orientation");
    near_color(pixels[6 * 16], green, "offscreen to offscreen bottom");

    renderer.begin(black);
    renderer.fill_rect({0, 0, 4, 4}, green); // Pending batch must land in the window.
    renderer.set_target(canvas);
    renderer.set_clip(PixelRect{0, 0, 1, 1});
    renderer.clear(blue); // Clear ignores clip.
    renderer.set_clip(std::nullopt);
    renderer.fill_rect({12, 4, 4, 4}, red); // Default view must use target dimensions.
    renderer.reset_target();
    renderer.draw(canvas.texture(), {16, 0, 16, 8});
    // Reading a different target must restore the window and pending draw order.
    canvas.read_pixels(pixels);
    renderer.fill_rect({40, 0, 4, 4}, green);
    image.read(renderer);
    near_color(image.at(1, 1), green, "queued draws precede target switch");
    near_color(image.at(17, 1), blue, "switch preserves clear and correct target binding");
    near_color(image.at(30, 6), red, "target-sized default view");
    near_color(image.at(41, 1), green, "readback restores previous framebuffer");
    renderer.end();

    renderer.set_view({0, 0, 100, 100});
    renderer.begin(canvas);
    renderer.fill_rect({50, 50, 50, 50}, green);
    renderer.end();
    canvas.read_pixels(pixels);
    near_color(pixels[6 * 16 + 12], green, "custom view persists across targets");
    near_color(pixels[0], {0, 0, 0, 0}, "custom view leaves other region clear");
    renderer.reset_view();

    // Moves preserve the stable Texture address used by sprites and active state.
#if defined(SIMPLEGL_TEST_TEXT)
    {
        auto text_canvas = renderer.create_render_texture({64, 32});
        Font label(renderer, SIMPLEGL_TEST_FONT, {.pixel_size = 18, .characters = U"A"});
        renderer.begin(text_canvas);
        label.draw(renderer, "A", {2, 2}, red);
        renderer.end();
        std::array<Color, 64 * 32> glyph_pixels;
        text_canvas.read_pixels(glyph_pixels);
        bool found_ink = false;
        for (const Color color : glyph_pixels) {
            if (color.a > 100 && color.r > 240 && color.g < 10) found_ink = true;
        }
        expect(found_ink, "font atlas draws into transparent render texture");
    }
#endif
    const Texture* stable = &canvas.texture();
    renderer.begin(canvas);
    renderer.fill_rect({0, 0, 16, 8}, red);
    auto moved = std::move(canvas);
    expect(!canvas && &moved.texture() == stable, "move preserves target texture reference");
    moved = {}; // Active-target destruction submits then returns to the window.
    expect(renderer.target_size() == renderer.framebuffer_size(), "destroy active target safely detaches");
    renderer.fill_rect({0, 0, 4, 4}, green);
    renderer.end();

    auto pending = renderer.create_render_texture({4, 4});
    renderer.begin(pending, red);
    renderer.end();
    renderer.begin(black);
    renderer.draw(pending.texture(), {0, 0, 4, 4});
    pending = {}; // Sampler destruction must submit the queued draw first.
    image.read(renderer);
    near_color(image.at(1, 1), red, "destroy sampled target flushes its pending batch");
    renderer.end();

    RenderTexture empty;
    expect_throw<std::logic_error>([&] { (void)empty.texture(); }, "empty target texture access");
    expect_throw<std::invalid_argument>([&] { renderer.begin(empty); }, "empty begin target");
    expect_throw<std::invalid_argument>([&] { (void)renderer.create_render_texture({0, 1}); }, "zero target size");
    expect_throw<std::invalid_argument>([&] { (void)renderer.create_render_texture({std::numeric_limits<int>::max(), 1}); }, "oversized target");
    expect_throw<std::invalid_argument>([&] { (void)renderer.create_render_texture({1, 1}, {.filter = static_cast<Filter>(99)}); }, "invalid target filter");
    expect_throw<std::invalid_argument>([&] { copy.read_pixels(std::span<Color>(pixels).first(1)); }, "target readback size validation");
    expect_throw<std::logic_error>([&] { renderer.set_target(copy); }, "target switch requires frame");
    expect_throw<std::logic_error>([&] { renderer.clear(); }, "clear requires frame");
    {
        Renderer other(test_options());
        auto foreign = other.create_render_texture({4, 4});
        expect_throw<std::invalid_argument>([&] { renderer.begin(foreign); }, "foreign begin target");
        renderer.begin();
        expect_throw<std::invalid_argument>([&] { renderer.set_target(foreign); }, "foreign target switch");
        renderer.end();
    }
    RenderTexture survivor;
    {
        Renderer temporary(test_options());
        survivor = temporary.create_render_texture({2, 2});
        temporary.begin(survivor, green);
        // Exercise renderer destruction with an unfinished offscreen frame.
    }
    std::array<Color, 4> surviving_pixels;
    survivor.read_pixels(surviving_pixels);
    near_color(surviving_pixels[0], green, "render texture retains context after renderer destruction");
    survivor = {};
    std::puts("PASS render targets, orientation, regions, switches, readback, moves, lifetimes, feedback and validation");
}

void render_texture_alpha(Renderer& renderer) {
    auto layer = renderer.create_render_texture({8, 8}, {.filter = Filter::linear});
    auto nested = renderer.create_render_texture({8, 8});
    std::array<Color, 64> pixels;
    renderer.begin(layer);
    renderer.fill_rect({0, 0, 8, 8}, {255, 0, 0, 128});
    renderer.end();
    layer.read_pixels(pixels);
    near_color(pixels[0], {255, 0, 0, 128}, "readback converts associated to straight RGBA");
    renderer.begin(nested);
    renderer.draw(layer.texture(), {0, 0, 8, 8});
    renderer.end();
    nested.read_pixels(pixels);
    near_color(pixels[0], {255, 0, 0, 128}, "nested transparent compositing avoids double alpha");
    renderer.begin(blue);
    renderer.draw(nested.texture(), {0, 0, 8, 8});
    renderer.draw(nested.texture(), {8, 0, 8, 8}, {.tint = {128, 255, 255, 128}});
    Image image(renderer);
    image.read(renderer);
    near_color(image.at(2, 2), {128, 0, 127, 255}, "transparent layer over blue");
    near_color(image.at(10, 2), {32, 0, 191, 255}, "premultiplied layer RGB and alpha tint");
    renderer.end();
    renderer.begin(layer, {0, 255, 0, 128});
    renderer.end();
    layer.read_pixels(pixels);
    near_color(pixels[0], {0, 255, 0, 128}, "transparent colored clear round trip");
    renderer.set_blend(Blend::opaque);
    renderer.begin(layer);
    renderer.fill_rect({0, 0, 8, 8}, {255, 0, 0, 128});
    renderer.end();
    layer.read_pixels(pixels);
    near_color(pixels[0], {255, 0, 0, 128}, "opaque offscreen writes maintain associated storage");
    renderer.begin(black);
    renderer.draw(layer.texture(), {0, 0, 8, 8});
    image.read(renderer);
    near_color(image.at(2, 2), {255, 0, 0, 128}, "opaque window draw converts associated texture");
    renderer.end();
    renderer.set_blend(Blend::alpha);
    std::puts("PASS offscreen transparency, nested compositing, colored clear, tint and opaque mode");
}

void sprites_and_image_files(Renderer& renderer) {
    const std::array<Color, 4> data{red, green, blue, Color{255, 255, 255, 128}};
    auto raw = renderer.create_texture({2, 2}, data);
    Sprite sprite(raw);
    sprite.position = {4, 4};
    sprite.scale = {4, 4};
    renderer.begin(black);
    renderer.draw(sprite);
    Sprite mirrored = sprite;
    mirrored.position = {16, 4};
    mirrored.scale.x = -4;
    renderer.draw(mirrored);
    Sprite region(raw);
    region.set_region(Rect{0, 0, 1, 1});
    region.position = {28, 4};
    region.scale = {4, 4};
    region.tint = {128, 255, 255, 128};
    renderer.draw(region);
    Sprite rotated = sprite;
    rotated.position = {40, 4};
    rotated.origin = {0.5f, 0.5f};
    rotated.rotation = std::numbers::pi_v<float>;
    renderer.draw(rotated);
    Image image(renderer);
    image.read(renderer);
    near_color(image.at(5, 5), red, "sprite position and scale");
    near_color(image.at(5, 10), blue, "sprite top-left image convention");
    near_color(image.at(17, 5), green, "negative sprite scale mirrors X");
    near_color(image.at(29, 5), {64, 0, 0, 255}, "sprite atlas region and tint");
    near_color(image.at(46, 10), red, "sprite rotation around normalized center");
    renderer.end();
    region.set_texture(raw, false);
    expect(region.region().has_value(), "retain source region on texture change");
    region.set_texture(raw);
    expect(!region.region(), "reset source region on texture change");
    expect_throw<std::invalid_argument>([&] { region.set_region(Rect{0, 0, 3, 1}); }, "sprite region validation");
    Sprite empty;
    expect_throw<std::logic_error>([&] { empty.set_region(Rect{0, 0, 1, 1}); }, "empty sprite region validation");
    renderer.begin();
    expect_throw<std::logic_error>([&] { renderer.draw(empty); }, "drawing empty sprite");
    sprite.scale.x = std::numeric_limits<float>::infinity();
    expect_throw<std::invalid_argument>([&] { renderer.draw(sprite); }, "sprite invalid scale");
    renderer.end();

    for (const char* filename : {"checker.png", "checker.bmp", "checker.tga", "red.jpg"}) {
        const std::string path = std::string(SIMPLEGL_IMAGE_ASSETS) + '/' + filename;
        auto loaded = renderer.load_texture(path.c_str());
        Sprite from_file(loaded);
        from_file.scale = {4, 4};
        renderer.begin(black);
        renderer.draw(from_file);
        image.read(renderer);
        near_color(image.at(1, 1), red, "file texture attached to sprite", 3);
        if (std::string_view(filename) != "red.jpg") {
            near_color(image.at(5, 1), green, "file top row orientation");
            near_color(image.at(1, 5), blue, "file bottom row orientation");
            const bool bmp = std::string_view(filename) == "checker.bmp";
            near_color(image.at(5, 5), bmp ? Color{} : Color{128, 128, 128, 255}, "decoded file alpha");
        }
        renderer.end();
    }
    for (const char* filename : {"missing.png", "invalid.png", "truncated.png"}) {
        const std::string path = std::string(SIMPLEGL_IMAGE_ASSETS) + '/' + filename;
        expect_throw<std::runtime_error>([&] { (void)renderer.load_texture(path.c_str()); }, "image file error handling");
    }
    expect_throw<std::invalid_argument>([&] { (void)renderer.load_texture(nullptr); }, "null image path");
    expect_throw<std::invalid_argument>([&] { (void)renderer.load_texture(""); }, "empty image path");
    std::puts("PASS core sprites: raw/file textures, position, scale, reflection, rotation, pivot, tint, regions and image errors");
}

void allocation_check(Renderer& renderer) {
#if defined(__SANITIZE_ADDRESS__)
    (void)renderer;
    std::puts("Allocation counting is checked separately in the non-ASan build.");
#else
#if defined(SIMPLEGL_TEST_TEXT)
    Font label(renderer, SIMPLEGL_TEST_FONT, {.pixel_size = 14, .characters = U"Pong123"});
#endif
    const auto render = [&] {
        renderer.begin();
        for (int index = 0; index < 101; ++index) {
            renderer.fill_rect({0, 0, 8, 8}, red);
        }
#if defined(SIMPLEGL_TEST_TEXT)
        expect(label.measure("Pong 123").size.x > 0, "cached font measurement");
        label.draw(renderer, "Pong 123", {8, 8});
#endif
        renderer.end();
    };
    for (int frame = 0; frame < 10; ++frame) render();
    allocation_count.store(0);
    track_allocations.store(true);
    for (int frame = 0; frame < 20; ++frame) render();
    track_allocations.store(false);
    expect(allocation_count.load() == 0, "steady rendering must not allocate C++ heap storage");
    std::puts("PASS zero observed C++ allocations across 20 warmed frames");
    auto canvas = renderer.create_render_texture({32, 16});
    Sprite sprite(canvas.texture());
    sprite.scale = {2, 2};
    const auto offscreen_frame = [&] {
        renderer.begin(canvas);
        renderer.fill_rect({0, 0, 16, 16}, red);
        renderer.end();
        renderer.begin();
        renderer.draw(sprite);
        renderer.set_target(canvas);
        renderer.fill_rect({16, 0, 16, 16}, green);
        renderer.reset_target();
        renderer.draw(sprite);
        renderer.end();
    };
    for (int frame = 0; frame < 10; ++frame) offscreen_frame();
    allocation_count.store(0);
    track_allocations.store(true);
    for (int frame = 0; frame < 20; ++frame) offscreen_frame();
    track_allocations.store(false);
    expect(allocation_count.load() == 0, "render textures, switches and sprites must not allocate per frame");
    std::puts("PASS zero observed C++ allocations across 20 warmed offscreen/sprite frames");
#if defined(SIMPLEGL_TEST_3D)
    Renderer depth_renderer({.size = {64, 64}, .vsync = false, .hidden = true, .depth_buffer = true});
    Renderer3D meshes(depth_renderer);
    const MeshData triangle{{{{-0.5f, -0.5f, 0}, red}, {{0.5f, -0.5f, 0}, red}, {{0, 0.5f, 0}, red}},
                            {0, 1, 2}, {}};
    const auto mesh = meshes.create_mesh(triangle);
    const auto frame_3d = [&] {
        depth_renderer.begin();
        meshes.draw(mesh, {});
        depth_renderer.fill_rect({0, 0, 4, 4}, green);
        depth_renderer.end();
    };
    for (int frame = 0; frame < 10; ++frame) frame_3d();
    allocation_count.store(0);
    track_allocations.store(true);
    for (int frame = 0; frame < 20; ++frame) frame_3d();
    track_allocations.store(false);
    expect(allocation_count.load() == 0, "3D/2D rendering must not allocate C++ heap storage");
    std::puts("PASS zero observed C++ allocations across 20 warmed mixed 3D/2D frames");
#endif
#endif
}

void resize_and_repeated_state(Renderer& renderer) {
    renderer.set_view({0, 0, 64, 64});
    renderer.begin();
    renderer.fill_rect({0, 0, 8, 8}, red);
    renderer.set_view({0, 0, 64, 64});
    renderer.set_clip(std::nullopt);
    renderer.set_blend(Blend::alpha);
    renderer.fill_rect({10, 0, 8, 8}, green);
    renderer.end();
    expect(renderer.stats().draw_calls == 1, "unchanged state must not split batches");
    renderer.reset_view();

    SDL_Window* window = SDL_GetWindowFromID(renderer.window_id());
    // A hidden Wayland surface defers native resize until mapped. Exercise the
    // normal visible-window resize path, then return the test window to hidden.
    expect(SDL_ShowWindow(window), "show window for native resize");
    expect(SDL_SyncWindow(window), "wait for window mapping");
    renderer.begin();
    renderer.end(); // Attach the first visible buffer before requesting a new size.
    expect(SDL_SyncWindow(window), "wait for first visible buffer");
    // Stay above the compositor/title bar minimum dimensions.
    expect(SDL_SetWindowSize(window, 320, 240), "resize window");
    expect(SDL_SyncWindow(window), "wait for resize");
    // Wayland configure/acknowledgement and presentation are asynchronous.
    // Drive the same event/present loop a real application uses, with a bound.
    for (int attempt = 0; attempt < 100; ++attempt) {
        SDL_PumpEvents();
        // Initial client-side decoration configure events can supersede an
        // early resize request. Reissue only if SDL itself still reports the
        // wrong window size; an EGL/viewport mismatch must still fail below.
        if (attempt > 0 && attempt % 10 == 0) {
            int width = 0;
            int height = 0;
            expect(SDL_GetWindowSize(window, &width, &height), "query native resize state");
            if (width != 320 || height != 240) {
                expect(SDL_SetWindowSize(window, 320, 240), "resize after initial configure");
                expect(SDL_SyncWindow(window), "wait for reissued resize");
            }
        }
        renderer.begin();
        const bool resized = renderer.framebuffer_size() == Size{320, 240};
        renderer.end();
        if (resized) break;
        SDL_Delay(5);
    }
    renderer.begin();
    if (renderer.framebuffer_size() != Size{320, 240}) {
        int window_width = 0;
        int window_height = 0;
        int pixel_width = 0;
        int pixel_height = 0;
        SDL_GetWindowSize(window, &window_width, &window_height);
        SDL_GetWindowSizeInPixels(window, &pixel_width, &pixel_height);
        std::fprintf(stderr, "resize got EGL %dx%d, SDL window %dx%d, pixels %dx%d\n", renderer.framebuffer_size().width,
                     renderer.framebuffer_size().height, window_width, window_height, pixel_width, pixel_height);
    }
    expect(renderer.framebuffer_size() == Size{320, 240}, "actual framebuffer size follows resize");
    renderer.fill_rect({312, 232, 8, 8}, green);
    Image image(renderer);
    image.read(renderer);
    near_color(image.at(316, 236), green, "resized viewport and default view");
    renderer.end();
    expect(SDL_SetWindowSize(window, 64, 64), "restore window size");
    expect(SDL_SyncWindow(window), "wait for restored size");
    SDL_PumpEvents();
    expect(SDL_HideWindow(window), "hide window after resize");
}

} // namespace

int main() {
    static_assert(!std::is_copy_constructible_v<Texture>);
    static_assert(std::is_nothrow_move_constructible_v<Texture>);
    static_assert(!std::is_copy_constructible_v<Renderer>);
    static_assert(!std::is_copy_constructible_v<RenderTexture>);
    static_assert(std::is_nothrow_move_constructible_v<RenderTexture>);
    static_assert(std::is_copy_constructible_v<Sprite>);
    try {
        // Test that the renderer releases only its own SDL subsystem references.
        expect(SDL_InitSubSystem(SDL_INIT_EVENTS), "application SDL events initialization");
        expect_throw<std::invalid_argument>([] { Renderer invalid(test_options(0)); }, "zero batch capacity");
        {
            Renderer renderer(test_options());
            std::printf("API: %s\nGPU: %s\n", renderer.graphics_version(), renderer.gpu_name());
            batching_and_pixels(renderer);
            std::puts("PASS batching, pixels, capacity boundaries, culling, statistics");
            textures_and_order(renderer);
            std::puts("PASS textures, atlas, flips, painter order, pending bindings");
            resource_mutation(renderer);
            std::puts("PASS updates, destruction, moves, filter changes");
            coverage_masks(renderer);
            std::puts("PASS single-channel masks, updates, and format validation");
            state_and_transforms(renderer);
            std::puts("PASS clipping, blending, alpha, view, rotation, overflow handling");
            validation(renderer);
            std::puts("PASS input and frame-state validation");
            independent_contexts_and_lifetimes(renderer);
            std::puts("PASS independent contexts and resource lifetimes");
            render_textures(renderer);
            render_texture_alpha(renderer);
            sprites_and_image_files(renderer);
            resize_and_repeated_state(renderer);
            std::puts("PASS resizing, pixel viewport, and unchanged state batching");
            allocation_check(renderer);
            expect(glGetError() == GL_NO_ERROR, "no pending GLES errors after integration tests");
        }
        expect((SDL_WasInit(SDL_INIT_EVENTS) & SDL_INIT_EVENTS) != 0, "application SDL ownership preserved");
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
        std::puts("All simplegl integration tests passed.");
    } catch (const std::exception& error) {
        track_allocations.store(false);
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        SDL_Quit();
        return 1;
    }
}
