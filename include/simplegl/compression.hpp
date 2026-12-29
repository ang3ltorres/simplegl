#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace simplegl {

// A single LZ4 block without a file header. Store the original length and
// integrity check in the enclosing format. Empty input encodes as no bytes.
[[nodiscard]] std::vector<std::byte> compress_block(std::span<const std::byte> source);

// The caller decides how much memory to allocate before decoding untrusted
// input. Returns false unless exactly destination.size() bytes were decoded.
[[nodiscard]] bool decompress_block(std::span<const std::byte> source,
                                    std::span<std::byte> destination) noexcept;

} // namespace simplegl
