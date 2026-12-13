#include <simplegl/font.hpp>

#include <SDL3/SDL_init.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_FONT_FORMATS_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace simplegl {
namespace {

void check_ft(FT_Error error, const char* operation) {
    if (error) throw std::runtime_error(std::string(operation) + ": FreeType error " + std::to_string(error));
}

struct FreeTypeSession {
    FT_Library library{};
    FT_Face face{};
    ~FreeTypeSession() {
        if (face) FT_Done_Face(face);
        if (library) FT_Done_FreeType(library);
    }
};

float pixels(FT_Pos value) { return static_cast<float>(value) / 64.0f; }

// Decode one scalar without temporary strings. Invalid input consumes one byte
// and produces the same visible fallback as an uncached character.
char32_t next_character(std::string_view& text) noexcept {
    const auto first = static_cast<unsigned char>(text.front());
    if (first < 0x80) { text.remove_prefix(1); return first; }
    unsigned int length = 0;
    char32_t value = 0;
    char32_t minimum = 0;
    if (first >= 0xC2 && first <= 0xDF) { length = 2; value = first & 0x1F; minimum = 0x80; }
    else if (first >= 0xE0 && first <= 0xEF) { length = 3; value = first & 0x0F; minimum = 0x800; }
    else if (first >= 0xF0 && first <= 0xF4) { length = 4; value = first & 0x07; minimum = 0x10000; }
    else { text.remove_prefix(1); return U'?'; }
    if (text.size() < length) { text.remove_prefix(1); return U'?'; }
    for (unsigned int index = 1; index < length; ++index) {
        const auto byte = static_cast<unsigned char>(text[index]);
        if ((byte & 0xC0) != 0x80) { text.remove_prefix(1); return U'?'; }
        value = (value << 6) | (byte & 0x3F);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        text.remove_prefix(1);
        return U'?';
    }
    text.remove_prefix(length);
    return value;
}

struct Glyph {
    char32_t character{};
    FT_UInt font_index{};
    Rect source{};
    Vec2 bearing{};
    float advance{};
};

struct KerningPair {
    std::uint32_t key{};
    float advance{};
};

} // namespace

namespace detail {

struct FontState {
    Texture atlas;
    std::string family;
    std::uint32_t pixel_size{};
    float line_height{};
    float ascender{};
    std::vector<Glyph> glyphs;
    std::vector<KerningPair> kerning;
    std::array<std::uint16_t, 128> ascii{};
    std::size_t fallback{};

    std::size_t glyph_index(char32_t character) const noexcept {
        if (character < ascii.size()) return ascii[static_cast<std::size_t>(character)];
        const auto found = std::ranges::lower_bound(glyphs, character, {}, &Glyph::character);
        if (found == glyphs.end() || found->character != character) return fallback;
        return static_cast<std::size_t>(found - glyphs.begin());
    }

    float pair_advance(std::size_t left, std::size_t right) const noexcept {
        if (kerning.empty()) return 0;
        const auto key = static_cast<std::uint32_t>(left * glyphs.size() + right);
        const auto found = std::ranges::lower_bound(kerning, key, {}, &KerningPair::key);
        return found != kerning.end() && found->key == key ? found->advance : 0;
    }

    template<class Emit>
    TextMetrics layout(std::string_view text, Emit&& emit) const {
        if (text.empty()) return {};
        float pen_x = 0;
        float line_y = 0;
        float width = 0;
        float min_x = std::numeric_limits<float>::max();
        float min_y = min_x;
        float max_x = std::numeric_limits<float>::lowest();
        float max_y = max_x;
        bool has_ink = false;
        std::size_t previous = glyphs.size();
        while (!text.empty()) {
            const char32_t character = next_character(text);
            if (character == U'\r') continue;
            if (character == U'\n') {
                width = std::max(width, pen_x);
                pen_x = 0;
                line_y += line_height;
                previous = glyphs.size();
                continue;
            }
            if (character == U'\t') {
                pen_x += glyphs[glyph_index(U' ')].advance * 4;
                previous = glyphs.size();
                continue;
            }
            const std::size_t index = glyph_index(character);
            const auto& glyph = glyphs[index];
            if (previous != glyphs.size()) pen_x += pair_advance(previous, index);
            if (glyph.source.width > 0 && glyph.source.height > 0) {
                const Rect ink{pen_x + glyph.bearing.x, line_y + ascender - glyph.bearing.y,
                               glyph.source.width, glyph.source.height};
                min_x = std::min(min_x, ink.x);
                min_y = std::min(min_y, ink.y);
                max_x = std::max(max_x, ink.x + ink.width);
                max_y = std::max(max_y, ink.y + ink.height);
                has_ink = true;
                emit(glyph, ink);
            }
            pen_x += glyph.advance;
            previous = index;
        }
        return {{std::max(width, pen_x), line_y + line_height},
                has_ink ? Rect{min_x, min_y, max_x - min_x, max_y - min_y} : Rect{}};
    }
};

} // namespace detail

Font::Font(Renderer& renderer, const char* path, const FontOptions& options) {
    if (!SDL_IsMainThread()) throw std::logic_error("fonts must be created on the renderer's main thread");
    if (!path || !*path || options.pixel_size == 0 || options.pixel_size > 512 ||
        options.atlas_width < 16 || options.atlas_width > 4096 ||
        options.max_atlas_height < 16 || options.max_atlas_height > 4096 || options.characters.size() > 1024) {
        throw std::invalid_argument("invalid TrueType path, pixel size, character count, or atlas limits");
    }
    FreeTypeSession ft;
    check_ft(FT_Init_FreeType(&ft.library), "initializing FreeType");
    check_ft(FT_New_Face(ft.library, path, 0, &ft.face), "opening TrueType font");
    const char* format = FT_Get_Font_Format(ft.face);
    if (!format || std::strcmp(format, "TrueType") != 0 || !FT_IS_SCALABLE(ft.face)) {
        throw std::invalid_argument("only scalable TrueType outlines are supported");
    }
    check_ft(FT_Select_Charmap(ft.face, FT_ENCODING_UNICODE), "selecting Unicode character map");
    check_ft(FT_Set_Pixel_Sizes(ft.face, 0, options.pixel_size), "setting font pixel size");

    state_ = std::make_unique<detail::FontState>();
    auto& result = *state_;
    result.family = ft.face->family_name ? ft.face->family_name : "Unknown";
    result.pixel_size = options.pixel_size;
    result.ascender = pixels(ft.face->size->metrics.ascender);
    result.line_height = std::max(1.0f, pixels(ft.face->size->metrics.height));

    std::vector<char32_t> characters;
    if (options.characters.empty()) {
        for (char32_t character = U' '; character <= U'~'; ++character) characters.push_back(character);
    } else {
        characters.assign(options.characters.begin(), options.characters.end());
    }
    characters.push_back(U'?');
    characters.push_back(U' ');
    std::ranges::sort(characters);
    const auto duplicates = std::ranges::unique(characters);
    characters.erase(duplicates.begin(), duplicates.end());
    if (characters.size() > 1024) throw std::invalid_argument("at most 1024 unique glyphs can be baked");
    result.glyphs.reserve(characters.size());

    const auto atlas_width = static_cast<std::size_t>(options.atlas_width);
    const auto atlas_capacity = atlas_width * static_cast<std::size_t>(options.max_atlas_height);
    const auto coverage = std::make_unique_for_overwrite<std::uint8_t[]>(atlas_capacity);
    const std::span atlas_pixels(coverage.get(), atlas_capacity);
    // Clear only the rows that reach the GPU, including the transparent glyph borders.
    std::size_t initialized_bytes = 2 * atlas_width;
    std::ranges::fill(atlas_pixels.first(initialized_bytes), 0);
    int cursor_x = 1;
    int cursor_y = 1;
    int row_height = 0;
    for (const char32_t character : characters) {
        if (character > 0x10FFFF || (character >= 0xD800 && character <= 0xDFFF)) {
            throw std::invalid_argument("font character set contains an invalid Unicode scalar");
        }
        if (character < U' ' || character == 0x7F) continue;
        const FT_UInt index = FT_Get_Char_Index(ft.face, static_cast<FT_ULong>(character));
        if (index == 0 && character != U'?' && character != U' ') continue;
        check_ft(FT_Load_Glyph(ft.face, index, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP), "loading TrueType glyph");
        check_ft(FT_Render_Glyph(ft.face->glyph, FT_RENDER_MODE_NORMAL), "rasterizing TrueType glyph");
        const auto& slot = *ft.face->glyph;
        const auto& bitmap = slot.bitmap;
        Glyph glyph{character, index, {},
                     {static_cast<float>(slot.bitmap_left), static_cast<float>(slot.bitmap_top)},
                     pixels(slot.advance.x)};
        if (bitmap.width != 0 && bitmap.rows != 0) {
            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.num_grays != 256 ||
                bitmap.width > static_cast<unsigned int>(options.atlas_width - 2) ||
                bitmap.rows > static_cast<unsigned int>(options.max_atlas_height - 2)) {
                throw std::runtime_error("glyph cannot fit in the grayscale font atlas");
            }
            const int width = static_cast<int>(bitmap.width);
            const int height = static_cast<int>(bitmap.rows);
            if (cursor_x + width + 1 > options.atlas_width) {
                cursor_x = 1;
                cursor_y += row_height + 2;
                row_height = 0;
            }
            const int required_height = cursor_y + height + 1;
            if (required_height > options.max_atlas_height) {
                throw std::runtime_error("font atlas is full; increase its limits or reduce the glyph set/size");
            }
            const auto required_bytes = atlas_width * static_cast<std::size_t>(required_height);
            if (required_bytes > initialized_bytes) {
                std::ranges::fill(atlas_pixels.subspan(initialized_bytes, required_bytes - initialized_bytes), 0);
                initialized_bytes = required_bytes;
            }
            glyph.source = {static_cast<float>(cursor_x), static_cast<float>(cursor_y),
                             static_cast<float>(width), static_cast<float>(height)};
            const auto stride = static_cast<std::ptrdiff_t>(bitmap.pitch);
            for (int row = 0; row < height; ++row) {
                const auto* source = bitmap.buffer + (stride >= 0 ? row * stride : (height - 1 - row) * -stride);
                auto* destination = coverage.get() + static_cast<std::size_t>(cursor_y + row) * atlas_width +
                                     static_cast<std::size_t>(cursor_x);
                std::copy_n(source, width, destination);
            }
            cursor_x += width + 2; // Transparent padding prevents filtering adjacent glyphs.
            row_height = std::max(row_height, height);
        }
        result.glyphs.push_back(glyph);
    }

    const auto fallback = std::ranges::find(result.glyphs, U'?', &Glyph::character);
    result.fallback = static_cast<std::size_t>(fallback - result.glyphs.begin());
    result.ascii.fill(static_cast<std::uint16_t>(result.fallback));
    for (std::size_t index = 0; index < result.glyphs.size(); ++index) {
        if (result.glyphs[index].character < result.ascii.size()) {
            result.ascii[static_cast<std::size_t>(result.glyphs[index].character)] = static_cast<std::uint16_t>(index);
        }
    }
    if (FT_HAS_KERNING(ft.face)) {
        // Store only nonzero pairs. No N*N kerning table is retained in RAM.
        for (std::size_t left = 0; left < result.glyphs.size(); ++left) {
            for (std::size_t right = 0; right < result.glyphs.size(); ++right) {
                FT_Vector adjustment{};
                check_ft(FT_Get_Kerning(ft.face, result.glyphs[left].font_index, result.glyphs[right].font_index,
                                        FT_KERNING_DEFAULT, &adjustment), "reading glyph kerning");
                if (adjustment.x != 0) {
                    result.kerning.push_back({static_cast<std::uint32_t>(left * result.glyphs.size() + right),
                                               pixels(adjustment.x)});
                }
            }
        }
    }
    const auto used_height = static_cast<int>(initialized_bytes / atlas_width);
    result.atlas = renderer.create_mask_texture({options.atlas_width, used_height},
        atlas_pixels.first(initialized_bytes));
    // ft and coverage are released here; only the GPU atlas and layout data remain.
}

Font::~Font() = default;
Font::Font(Font&&) noexcept = default;
Font& Font::operator=(Font&&) noexcept = default;
Font::operator bool() const noexcept { return state_ != nullptr; }

detail::FontState& Font::state() const {
    if (!state_) throw std::logic_error("cannot use a moved-from Font");
    return *state_;
}

std::string_view Font::family() const { return state().family; }
std::uint32_t Font::pixel_size() const { return state().pixel_size; }
float Font::line_height() const { return state().line_height; }
float Font::ascender() const { return state().ascender; }
Size Font::atlas_size() const { return state().atlas.size(); }
std::size_t Font::glyph_count() const { return state().glyphs.size(); }

TextMetrics Font::measure(std::string_view utf8) const {
    return state().layout(utf8, [](const Glyph&, Rect) {});
}

void Font::draw(Renderer& renderer, std::string_view utf8, Vec2 position, Color color) const {
    if (!std::isfinite(position.x) || !std::isfinite(position.y)) {
        throw std::invalid_argument("text position must be finite");
    }
    const auto& font = state();
    font.layout(utf8, [&](const Glyph& glyph, Rect destination) {
        destination.x += position.x;
        destination.y += position.y;
        renderer.draw_region(font.atlas, glyph.source, destination, {.tint = color});
    });
}

} // namespace simplegl
