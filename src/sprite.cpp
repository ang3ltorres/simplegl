#include <simplegl/simplegl.hpp>

#include <cmath>
#include <stdexcept>

namespace simplegl {
namespace {
void validate_region(const Texture& texture, const std::optional<Rect>& region) {
    if (!texture) throw std::invalid_argument("sprite texture is empty");
    if (!region) return;
    const Rect r = *region;
    if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.width) ||
        !std::isfinite(r.height) || r.x < 0 || r.y < 0 || r.width <= 0 || r.height <= 0 ||
        r.x + r.width > static_cast<float>(texture.size().width) ||
        r.y + r.height > static_cast<float>(texture.size().height)) {
        throw std::invalid_argument("sprite region must fit inside the texture");
    }
}
}

Sprite::Sprite(const Texture& texture) { set_texture(texture); }

void Sprite::set_texture(const Texture& texture, bool reset_region) {
    validate_region(texture, reset_region ? std::nullopt : region_);
    texture_ = &texture;
    if (reset_region) region_.reset();
}

void Sprite::set_region(std::optional<Rect> region) {
    if (!texture_) throw std::logic_error("attach a texture before setting a sprite region");
    validate_region(*texture_, region);
    region_ = region;
}

void Renderer::draw(const Sprite& sprite) {
    const Texture* image = sprite.texture();
    if (!image) throw std::logic_error("sprite has no texture");
    const Size size = image->size();
    const auto region = sprite.region();
    const Rect source = region.value_or(Rect{0, 0, static_cast<float>(size.width), static_cast<float>(size.height)});
    const Rect destination{sprite.position.x, sprite.position.y,
                           source.width * std::abs(sprite.scale.x), source.height * std::abs(sprite.scale.y)};
    const DrawOptions options{sprite.tint, sprite.rotation, sprite.origin,
                              sprite.flip_x != (sprite.scale.x < 0), sprite.flip_y != (sprite.scale.y < 0)};
    if (region) draw_region(*image, source, destination, options);
    else draw(*image, destination, options);
}
} // namespace simplegl
