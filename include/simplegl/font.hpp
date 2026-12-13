#pragma once

#include <simplegl/simplegl.hpp>

#include <cstdint>
#include <memory>
#include <string_view>

namespace simplegl {

struct FontOptions {
    std::uint32_t pixel_size{24};
    // Empty selects printable ASCII. Otherwise bake this exact Unicode set.
    // Space and '?' are always included; unsupported input falls back to '?'.
    std::u32string_view characters{};
    int atlas_width{512};
    int max_atlas_height{2048};
};

struct TextMetrics {
    Vec2 size{};       // Maximum line advance and total line height.
    Rect ink_bounds{}; // Visible glyph bounds relative to the text's top-left.
};

namespace detail { struct FontState; }

// Immutable, move-only TrueType font at a fixed raster size. Glyph coverage,
// metrics, and legacy kerning are baked once; drawing/measurement do not call
// FreeType or allocate C++ storage. The source face/file is released after baking.
// Like Texture, construct, draw, and destroy on the renderer's main thread.
class Font final {
public:
    Font(Renderer& renderer, const char* ttf_path, const FontOptions& options = {});
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
    Font(Font&&) noexcept;
    Font& operator=(Font&&) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept;
    [[nodiscard]] std::string_view family() const;
    [[nodiscard]] std::uint32_t pixel_size() const;
    [[nodiscard]] float line_height() const;
    [[nodiscard]] float ascender() const;
    [[nodiscard]] Size atlas_size() const;
    [[nodiscard]] std::size_t glyph_count() const;
    [[nodiscard]] TextMetrics measure(std::string_view utf8) const;

    // Position is the top of the first line, not its baseline. UTF-8, newlines,
    // carriage returns, and four-space tabs are supported. Invalid UTF-8 uses '?'.
    // Select Blend::alpha before drawing text; other renderer state is preserved.
    void draw(Renderer& renderer, std::string_view utf8, Vec2 position, Color color = {}) const;

private:
    detail::FontState& state() const;
    std::unique_ptr<detail::FontState> state_;
};

} // namespace simplegl
