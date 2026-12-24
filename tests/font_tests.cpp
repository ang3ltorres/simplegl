#include <simplegl/font.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace simplegl;

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Exception, class Function>
void expect_throw(Function&& operation, const char* message) {
    try { std::forward<Function>(operation)(); }
    catch (const Exception&) { return; }
    throw std::runtime_error(message);
}

WindowOptions window_options() {
    return {.title = "simplegl font tests", .size = {320, 160}, .batch_capacity = 256,
            .vsync = false, .hidden = true};
}

void metrics_and_pixels(Renderer& renderer) {
    Font font(renderer, SIMPLEGL_TEST_FONT, {.pixel_size = 32});
    expect(!font.family().empty(), "the chosen TrueType face must report a family");
    expect(font.pixel_size() == 32 && font.glyph_count() == 95, "default printable ASCII bake");
    expect(font.atlas_size().width == 512 && font.atlas_size().height < 2048, "atlas trims unused rows");
    expect(font.measure("").size == Vec2{}, "empty text has zero size");
    expect(font.measure("W").size.x > font.measure("I").size.x, "proportional glyph advances");
    expect(font.measure("A\nB").size.y == font.line_height() * 2, "multiline line height");
    expect(font.measure("AB").size == font.measure("A\rB").size, "carriage returns are ignored");
    expect(font.measure("\t").size.x == font.measure("    ").size.x, "four-space tabs");
    expect(font.measure("\xC0\xAF").size.x == font.measure("??").size.x, "invalid UTF-8 replacement");
    expect(font.measure(" ").ink_bounds == Rect{}, "spaces advance without ink");

    const auto frame = renderer.framebuffer_size();
    std::vector<Color> image(static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height));
    renderer.begin({0, 0, 0, 0});
    font.draw(renderer, "Pong", {12, 8}, {50, 160, 240, 200});
    renderer.read_pixels(image);
    expect(renderer.stats().rendered == 4 && renderer.stats().draw_calls == 1, "one quad per glyph in one batch");
    const Rect expected = font.measure("Pong").ink_bounds;
    int painted = 0;
    int antialiased = 0;
    int max_alpha = 0;
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) {
            const auto pixel = image[static_cast<std::size_t>(y * frame.width + x)];
            if (pixel.a == 0) continue;
            ++painted;
            if (pixel.a < 195 && pixel.a > 5) ++antialiased;
            max_alpha = std::max(max_alpha, static_cast<int>(pixel.a));
            expect(static_cast<float>(x) >= expected.x + 11 && static_cast<float>(x) <= expected.x + expected.width + 13 &&
                   static_cast<float>(y) >= expected.y + 7 && static_cast<float>(y) <= expected.y + expected.height + 9,
                   "raster pixels fit measured bearings/bounds");
            expect(std::abs(static_cast<int>(pixel.r) - 50 * static_cast<int>(pixel.a) / 255) <= 2 &&
                   std::abs(static_cast<int>(pixel.g) - 160 * static_cast<int>(pixel.a) / 255) <= 2,
                   "text tint and coverage use straight-alpha blending");
        }
    }
    expect(painted > 100 && antialiased > 10 && max_alpha >= 198, "glyphs contain solid and antialiased coverage");
    renderer.end();
    std::printf("PASS %.*s metrics and antialiased pixels, %zu glyphs, %dx%d R8 atlas\n",
                int(font.family().size()), font.family().data(), font.glyph_count(),
                font.atlas_size().width, font.atlas_size().height);
}

void unicode_moves_and_lifetimes(Renderer& renderer) {
    Font font(renderer, SIMPLEGL_TEST_FONT, {.pixel_size = 20, .characters = U"éA"});
    expect(font.glyph_count() == 4, "explicit Unicode glyph set plus space and fallback");
    renderer.begin();
    font.draw(renderer, "\xC3\xA9", {4, 4});
    font.draw(renderer, "\xE4\xB8\xAD", {30, 4}); // An uncached scalar uses one fallback glyph.
    renderer.end();
    expect(renderer.stats().rendered == 2, "UTF-8 scalars produce one glyph each");
    auto moved = std::move(font);
    expect(moved && !font, "font move ownership");
    expect_throw<std::logic_error>([&] { (void)font.measure("A"); }, "moved-from font validation");
    moved = Font(renderer, SIMPLEGL_TEST_FONT, {.pixel_size = 18, .characters = U"0123456789"});
    expect(moved.pixel_size() == 18, "font move assignment");
    {
        Renderer other(window_options());
        other.begin();
        expect_throw<std::invalid_argument>([&] { moved.draw(other, "1", {0, 0}); }, "foreign renderer atlas");
        other.end();
    }
    std::optional<Font> survivor;
    {
        Renderer temporary(window_options());
        survivor.emplace(temporary, SIMPLEGL_TEST_FONT, FontOptions{.pixel_size = 16, .characters = U"A"});
    }
    expect(survivor->measure("A").size.x > 0, "font metadata survives renderer wrapper");
    survivor.reset(); // Retained texture context is released safely.
    std::puts("PASS Unicode, fallback, moves, independent contexts, and font lifetimes");
}

void validation(Renderer& renderer) {
    expect_throw<std::invalid_argument>([&] { Font invalid(renderer, nullptr); }, "null font path");
    expect_throw<std::invalid_argument>([&] { Font invalid(renderer, SIMPLEGL_TEST_FONT, {.pixel_size = 0}); }, "zero size");
    expect_throw<std::runtime_error>([&] { Font invalid(renderer, "/simplegl-missing-font.ttf"); }, "missing font");
    expect_throw<std::runtime_error>([&] { Font invalid(renderer, SIMPLEGL_INVALID_FONT); }, "non-font input");
    expect_throw<std::runtime_error>([&] {
        Font full(renderer, SIMPLEGL_TEST_FONT,
                  {.pixel_size = 64, .characters = U"W", .atlas_width = 16, .max_atlas_height = 16});
    }, "font atlas overflow");
    expect_throw<std::invalid_argument>([&] {
        const std::u32string invalid(1, static_cast<char32_t>(0xD800));
        Font font(renderer, SIMPLEGL_TEST_FONT, {.characters = invalid});
    }, "invalid Unicode in cached glyph set");
    Font font(renderer, SIMPLEGL_TEST_FONT, {.characters = U"A"});
    expect_throw<std::invalid_argument>([&] {
        font.draw(renderer, "A", {std::numeric_limits<float>::infinity(), 0});
    }, "nonfinite text position");
    std::puts("PASS font input, atlas capacity, and moved-state validation");
}

} // namespace

int main() {
    static_assert(!std::is_copy_constructible_v<Font>);
    static_assert(std::is_nothrow_move_constructible_v<Font>);
    try {
        Renderer renderer(window_options());
        metrics_and_pixels(renderer);
        unicode_moves_and_lifetimes(renderer);
        validation(renderer);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
