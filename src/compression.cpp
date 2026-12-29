#include <simplegl/compression.hpp>

#include <lz4.h>

#include <limits>
#include <stdexcept>

namespace simplegl {

std::vector<std::byte> compress_block(std::span<const std::byte> source)
{
    if (source.empty()) return {};
    if (source.size() > LZ4_MAX_INPUT_SIZE) throw std::length_error("block too large");
    const auto length = int(source.size());
    const int capacity = LZ4_compressBound(length);
    std::vector<std::byte> data(static_cast<std::size_t>(capacity));
    const int size = LZ4_compress_default(reinterpret_cast<const char*>(source.data()),
        reinterpret_cast<char*>(data.data()), length, capacity);
    if (!size) throw std::runtime_error("block compression failed");
    data.resize(std::size_t(size));
    return data;
}

bool decompress_block(std::span<const std::byte> source, std::span<std::byte> destination) noexcept
{
    if (destination.empty() || source.empty()) return destination.empty() && source.empty();
    if (source.size() > std::numeric_limits<int>::max() || destination.size() > LZ4_MAX_INPUT_SIZE)
        return false;
    return LZ4_decompress_safe(reinterpret_cast<const char*>(source.data()),
        reinterpret_cast<char*>(destination.data()), int(source.size()), int(destination.size()))
        == int(destination.size());
}

} // namespace simplegl
