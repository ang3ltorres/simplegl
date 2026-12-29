#include <simplegl/gltf_scene.hpp>
#include "normal3d.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace simplegl {
namespace {
namespace fg = fastgltf;

#if defined(FASTGLTF_HAS_MEMORY_MAPPED_FILE)
using GltfFile = fg::MappedGltfFile;
#else
using GltfFile = fg::GltfDataBuffer;
#endif

[[noreturn]] void fail(std::string_view message) {
    throw std::runtime_error(std::string(message));
}

void check(fg::Error error) {
    if (error != fg::Error::None) fail(fg::getErrorMessage(error));
}

template<class Container>
auto& at(Container& items, std::size_t index, std::string_view message) {
    if (index >= items.size()) fail(message);
    return items[index];
}

bool unsigned_component(fg::ComponentType type) {
    return type == fg::ComponentType::UnsignedByte ||
           type == fg::ComponentType::UnsignedShort || type == fg::ComponentType::UnsignedInt;
}

void check_view(const fg::Asset& asset, std::size_t index) {
    const auto& view = at(asset.bufferViews, index, "invalid buffer view");
    const auto& buffer = at(asset.buffers, view.bufferIndex, "invalid buffer index");
    if (!std::holds_alternative<fg::sources::Array>(buffer.data) &&
        !std::holds_alternative<fg::sources::Vector>(buffer.data) &&
        !std::holds_alternative<fg::sources::ByteView>(buffer.data)) {
        fail("geometry buffer data is unavailable");
    }
}

void check_accessor(const fg::Asset& asset, const fg::Accessor& accessor) {
    check(fg::validateAccessorBounds(asset, accessor));
    if (accessor.bufferViewIndex) check_view(asset, *accessor.bufferViewIndex);
    if (!accessor.sparse) return;

    const auto& sparse = *accessor.sparse;
    if (sparse.count == 0 || sparse.count > accessor.count || !unsigned_component(sparse.indexComponentType)) {
        fail("invalid sparse accessor");
    }
    // fastgltf validates the base range. Check the sparse ranges separately
    // before passing the accessor to its typed iterator.
    fg::Accessor part{};
    part.count = sparse.count;
    part.type = fg::AccessorType::Scalar;
    part.componentType = sparse.indexComponentType;
    part.bufferViewIndex = sparse.indicesBufferView;
    part.byteOffset = sparse.indicesByteOffset;
    const auto check_sparse_part = [&] {
        check(fg::validateAccessorBounds(asset, part));
        check_view(asset, *part.bufferViewIndex);
        if (asset.bufferViews[*part.bufferViewIndex].byteStride) fail("sparse data must be tightly packed");
    };
    check_sparse_part();
    std::size_t next = 0;
    fg::iterateAccessor<std::uint32_t>(asset, part, [&](std::uint32_t index) {
        if (index < next || index >= accessor.count) fail("invalid sparse index");
        next = static_cast<std::size_t>(index) + 1;
    });
    part.type = accessor.type;
    part.componentType = accessor.componentType;
    part.bufferViewIndex = sparse.valuesBufferView;
    part.byteOffset = sparse.valuesByteOffset;
    check_sparse_part();
}

void include_position(Bounds3D& bounds, Vec3 p) {
    bounds.min = {std::min(bounds.min.x, p.x), std::min(bounds.min.y, p.y), std::min(bounds.min.z, p.z)};
    bounds.max = {std::max(bounds.max.x, p.x), std::max(bounds.max.y, p.y), std::max(bounds.max.z, p.z)};
}

std::uint8_t channel(float value) {
    if (!std::isfinite(value)) fail("nonfinite mesh color");
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

using JointMatrices = std::vector<fg::math::nmat4x4>;

Vec3 linear_column(const fg::math::nmat4x4& matrix, std::size_t i) {
    const auto& column = matrix.col(i);
    return {column[0], column[1], column[2]};
}

Mat4 copy_matrix(const fg::math::nmat4x4& matrix) {
    Mat4 result;
    for (std::size_t i = 0; i < 16; ++i) {
        result.values[i] = matrix.col(i / 4)[i % 4];
        if (!std::isfinite(result.values[i])) fail("invalid glTF transform");
    }
    return result;
}

JointMatrices joint_matrices(const fg::Asset& asset, const fg::Skin& skin, const JointMatrices& world,
                            const std::vector<bool>& visited, JointMatrices* inverse) {
    JointMatrices result;
    result.reserve(skin.joints.size());
    for (auto joint : skin.joints) {
        if (joint >= world.size() || !visited[joint]) fail("skin joint is outside the scene");
        result.push_back(world[joint]);
    }
    if (skin.inverseBindMatrices) {
        const auto& bind = at(asset.accessors, *skin.inverseBindMatrices, "invalid inverse bind accessor");
        if (bind.type != fg::AccessorType::Mat4 || bind.componentType != fg::ComponentType::Float ||
            bind.normalized || bind.count < result.size()) fail("invalid inverse bind matrices");
        check_accessor(asset, bind);
        if (inverse) inverse->resize(result.size());
        fg::iterateAccessorWithIndex<fg::math::fmat4x4>(asset, bind, [&](const auto& matrix, std::size_t index) {
            if (index >= result.size()) return;
            if (inverse) (*inverse)[index] = matrix;
            result[index] = result[index] * matrix;
        });
    }
    if (result.empty()) fail("skin contains no joints");
    return result;
}

void bake_skin(std::span<Vertex3D> vertices, std::span<Vec3> normals, const fg::Asset& asset,
               const fg::Primitive& primitive, const JointMatrices& matrices, std::span<SkinVertex> skin) {
    const auto joints = primitive.findAttribute("JOINTS_0");
    const auto weights = primitive.findAttribute("WEIGHTS_0");
    if (joints == primitive.attributes.end() || weights == primitive.attributes.end()) {
        fail("skinned primitive needs JOINTS_0 and WEIGHTS_0");
    }
    if (primitive.findAttribute("JOINTS_1") != primitive.attributes.end()) {
        fail("static skinning supports up to four influences per vertex");
    }
    const auto& joint_data = at(asset.accessors, joints->accessorIndex, "invalid joint accessor");
    const auto& weight_data = at(asset.accessors, weights->accessorIndex, "invalid weight accessor");
    using enum fg::ComponentType;
    const auto is_small_unsigned = [](auto type) { return type == UnsignedByte || type == UnsignedShort; };
    const bool valid_weights = weight_data.normalized
        ? is_small_unsigned(weight_data.componentType) : weight_data.componentType == Float;
    if (joint_data.type != fg::AccessorType::Vec4 || weight_data.type != fg::AccessorType::Vec4 ||
        joint_data.count != vertices.size() || weight_data.count != vertices.size() ||
        joint_data.normalized || !is_small_unsigned(joint_data.componentType) || !valid_weights) {
        fail("invalid skin attributes");
    }
    check_accessor(asset, joint_data);
    check_accessor(asset, weight_data);
    std::vector<fg::math::u16vec4> joint_indices(vertices.size());
    fg::copyFromAccessor<fg::math::u16vec4>(asset, joint_data, joint_indices.data());
    fg::iterateAccessorWithIndex<fg::math::fvec4>(asset, weight_data, [&](const auto& weight, std::size_t i) {
        const Vec3 p = vertices[i].position;
        const fg::math::nvec4 local(p.x, p.y, p.z, 1.0f);
        fg::math::nvec4 posed(0.0f);
        Vec3 x{}, y{}, z{};
        float total = 0.0f;
        for (std::size_t j = 0; j < 4; ++j) {
            const auto joint = joint_indices[i][j];
            if (joint >= matrices.size() || !std::isfinite(weight[j]) || weight[j] < 0.0f) {
                fail("invalid joint or weight");
            }
            if (skin.empty() && weight[j] != 0.0f) {
                const auto& matrix = matrices[joint];
                posed += (matrix * local) * weight[j];
                if (!normals.empty()) {
                    x = x + linear_column(matrix, 0) * weight[j];
                    y = y + linear_column(matrix, 1) * weight[j];
                    z = z + linear_column(matrix, 2) * weight[j];
                }
            }
            total += weight[j];
        }
        if (total <= 0.0f || !std::isfinite(total)) fail("invalid skin weight sum");
        if (!skin.empty()) {
            for (std::size_t j = 0; j < 4; ++j) {
                skin[i].joints[j] = static_cast<std::uint8_t>(joint_indices[i][j]);
                skin[i].weights[j] = weight[j] / total;
            }
            return;
        }
        const Vec3 result{posed[0] / total, posed[1] / total, posed[2] / total};
        if (!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z)) {
            fail("nonfinite skinned position");
        }
        vertices[i].position = result;
        if (!normals.empty()) {
            // Transform normals by the same blended deformation as positions.
            normals[i] = detail::unit_normal(detail::normal_transform(x, y, z).apply(normals[i]));
        }
    });
}

std::span<const std::byte> loaded_bytes(const fg::DataSource& source) {
    return std::visit([](const auto& item) -> std::span<const std::byte> {
        if constexpr (requires { item.bytes; }) return {item.bytes.data(), item.bytes.size()};
        return {};
    }, source);
}

MeshTexture load_texture(const fg::Asset& asset, std::size_t index) {
    const auto& texture = at(asset.textures, index, "invalid texture index");
    if (!texture.imageIndex) fail("base-color texture needs an image");
    const auto& image = at(asset.images, *texture.imageIndex, "invalid image index");
    auto bytes = loaded_bytes(image.data);
    if (const auto* source = std::get_if<fg::sources::BufferView>(&image.data)) {
        const auto& view = at(asset.bufferViews, source->bufferViewIndex, "invalid image buffer view");
        const auto& buffer = at(asset.buffers, view.bufferIndex, "invalid image buffer");
        const auto storage = loaded_bytes(buffer.data);
        if (view.byteOffset > storage.size() || view.byteLength > storage.size() - view.byteOffset) {
            fail("image buffer view exceeds its buffer");
        }
        bytes = storage.subspan(view.byteOffset, view.byteLength);
    }
    if (bytes.empty()) fail("image data is unavailable");
    MeshTexture result;
    result.image.assign(bytes.begin(), bytes.end());
    if (texture.samplerIndex) {
        const auto& sampler = at(asset.samplers, *texture.samplerIndex, "invalid sampler index");
        result.wrap_s = static_cast<MeshWrap>(sampler.wrapS);
        result.wrap_t = static_cast<MeshWrap>(sampler.wrapT);
        result.min_filter = static_cast<MeshFilter>(sampler.minFilter.value_or(fg::Filter::LinearMipMapLinear));
        result.mag_filter = static_cast<MeshFilter>(sampler.magFilter.value_or(fg::Filter::Linear));
    }
    return result;
}

void batch_materials(MeshData& mesh) {
    auto& ranges = mesh.draw_ranges;
    const auto material = [](const MeshDrawRange& range) {
        return std::tie(range.texture, range.alpha_cutoff, range.alpha_blend);
    };
    // Opaque surfaces supply depth for glass. Keep transparent surfaces in
    // authored order so grouping textures never swaps two overlapping layers.
    const auto before = [&](const MeshDrawRange& a, const MeshDrawRange& b) {
        if (a.alpha_blend != b.alpha_blend) return b.alpha_blend;
        return !a.alpha_blend && material(a) < material(b);
    };
    // Already grouped ranges can keep the original index buffer, including
    // single-material meshes and untextured models imported with materials.
    if (!std::ranges::is_sorted(ranges, before)) {
        std::ranges::stable_sort(ranges, before);
        std::vector<std::uint32_t> indices;
        indices.reserve(mesh.indices.size());
        for (auto& range : ranges) {
            const auto chunk = std::span(mesh.indices).subspan(range.first_index, range.index_count);
            range.first_index = indices.size();
            indices.insert(indices.end(), chunk.begin(), chunk.end());
        }
        mesh.indices.swap(indices);
    }

    auto write = ranges.begin();
    for (const auto& range : ranges) {
        if (write != ranges.begin() && material(*(write - 1)) == material(range)) {
            (write - 1)->index_count += range.index_count;
        } else {
            *write++ = range;
        }
    }
    ranges.erase(write, ranges.end());
    if (ranges.size() < ranges.capacity() / 2) ranges.shrink_to_fit();
}

void add_flat_normals(MeshData& mesh, std::size_t base, std::size_t first_index) {
    const auto index_count = mesh.indices.size() - first_index;
    constexpr auto max_vertices = static_cast<std::size_t>(std::numeric_limits<int>::max()) / sizeof(Vertex3D);
    if (index_count > max_vertices - base) fail("flat normals exceed GPU vertex limits");
    // The glTF default is a flat normal per triangle. Separate the corners
    // so faces that originally shared an index can keep different normals.
    const auto primitive = std::span(mesh.vertices).subspan(base);
    const std::vector<Vertex3D> source(primitive.begin(), primitive.end());
    std::vector<Vec2> uv;
    if (!mesh.texture_coordinates.empty()) {
        const auto coordinates = std::span(mesh.texture_coordinates).subspan(base);
        uv.assign(coordinates.begin(), coordinates.end());
        mesh.texture_coordinates.resize(base);
    }
    std::vector<SkinVertex> skin;
    if (!mesh.skin.empty()) {
        const auto weights = std::span(mesh.skin).subspan(base);
        skin.assign(weights.begin(), weights.end());
        mesh.skin.resize(base);
    }
    mesh.vertices.resize(base);
    mesh.normals.resize(base);
    for (std::size_t i = first_index; i < mesh.indices.size(); i += 3) {
        const Vertex3D a = source[mesh.indices[i] - base];
        const Vertex3D b = source[mesh.indices[i + 1] - base];
        const Vertex3D c = source[mesh.indices[i + 2] - base];
        const Vec3 n = detail::unit_normal(cross(b.position - a.position, c.position - a.position));
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const auto source_index = mesh.indices[i + corner] - base;
            if (!uv.empty()) mesh.texture_coordinates.push_back(uv[source_index]);
            if (!skin.empty()) mesh.skin.push_back(skin[source_index]);
            mesh.indices[i + corner] = static_cast<std::uint32_t>(mesh.vertices.size() + corner);
        }
        mesh.vertices.insert(mesh.vertices.end(), {a, b, c});
        mesh.normals.insert(mesh.normals.end(), 3, n == Vec3{} ? Vec3{0, 1, 0} : n);
    }
}

// Dense float attributes already have the native representation on little-endian
// targets. Copy each vector without assuming alignment or aliasing glTF bytes.
template<class Vector>
void visit_vectors(const fg::Asset& asset, const fg::Accessor& accessor, auto visit) {
    static_assert(std::is_trivially_copyable_v<Vector>);
    if (std::endian::native == std::endian::little && accessor.bufferViewIndex && !accessor.sparse &&
        accessor.componentType == fg::ComponentType::Float && !accessor.normalized &&
        sizeof(Vector) == fg::getElementByteSize(accessor.type, accessor.componentType)) {
        const auto view = *accessor.bufferViewIndex;
        const auto stride = asset.bufferViews[view].byteStride.value_or(sizeof(Vector));
        const auto bytes = fg::DefaultBufferDataAdapter{}(asset, view).subspan(accessor.byteOffset);
        for (std::size_t i = 0; i < accessor.count; ++i) {
            Vector value;
            std::memcpy(&value, bytes.data() + i * stride, sizeof(value));
            visit(value, i);
        }
    } else {
        fg::iterateAccessorWithIndex<Vector>(asset, accessor, visit);
    }
}

struct Geometry {
    std::size_t node;
    const fg::Primitive& primitive;
    const fg::Accessor& positions;
    const fg::Accessor* indices;
};

struct MeshPlan {
    std::vector<Geometry> parts;
    std::size_t vertex_count{};
    std::size_t index_count{};
    bool has_uv{};
};

void plan_primitive(MeshPlan& plan, std::size_t node, const fg::Asset& asset,
                    const fg::Primitive& primitive, const GltfOptions& options) {
    using enum fg::PrimitiveType;
    if (primitive.type != Triangles && primitive.type != TriangleStrip && primitive.type != TriangleFan) return;

    const auto position = primitive.findAttribute("POSITION");
    if (position == primitive.attributes.end()) fail("triangle primitive needs POSITION");
    const auto& positions = at(asset.accessors, position->accessorIndex, "invalid position accessor");
    if (positions.type != fg::AccessorType::Vec3 || positions.componentType != fg::ComponentType::Float ||
        positions.normalized) fail("POSITION must contain float VEC3 values");
    check_accessor(asset, positions);

    const fg::Accessor* indices = nullptr;
    if (primitive.indicesAccessor) {
        indices = &at(asset.accessors, *primitive.indicesAccessor, "invalid index accessor");
        if (indices->type != fg::AccessorType::Scalar || !unsigned_component(indices->componentType) ||
            indices->normalized) fail("indices must be unsigned integers");
        check_accessor(asset, *indices);
    }
    const auto count = indices ? indices->count : positions.count;
    if (count < 3 || (primitive.type == Triangles && count % 3 != 0)) fail("invalid triangle index count");
    const auto triangle_count = primitive.type == Triangles ? count / 3 : count - 2;
    constexpr auto max_indices = static_cast<std::size_t>(std::numeric_limits<int>::max());
    constexpr auto max_vertices = max_indices / sizeof(Vertex3D);
    if (positions.count > max_vertices - plan.vertex_count ||
        triangle_count > (max_indices - plan.index_count) / 3) fail("mesh exceeds GPU draw limits");
    const bool flat = options.load_normals && primitive.findAttribute("NORMAL") == primitive.attributes.end();
    const auto vertices = flat ? triangle_count * 3 : positions.count;
    if (vertices > max_vertices - plan.vertex_count) fail("flat normals exceed GPU vertex limits");
    plan.vertex_count += vertices;
    plan.index_count += triangle_count * 3;
    if (options.load_textures && primitive.materialIndex) {
        const auto& material = at(asset.materials, *primitive.materialIndex, "invalid material index");
        if (material.pbrData.baseColorTexture) plan.has_uv = true;
    }
    plan.parts.push_back({node, primitive, positions, indices});
}

void append_primitive(MeshData& mesh, const fg::Asset& asset, const Geometry& part,
                      const fg::math::nmat4x4& world, const JointMatrices* skin, const GltfOptions& options,
                      std::vector<std::optional<std::size_t>>& texture_indices) {
    using enum fg::PrimitiveType;
    const auto& primitive = part.primitive;
    const auto& positions = part.positions;
    const auto* indices = part.indices;
    const auto base = mesh.vertices.size();
    const auto first_index = mesh.indices.size();
    // Invalid authored normals can also force expansion to flat triangles.
    constexpr auto max_vertices = static_cast<std::size_t>(std::numeric_limits<int>::max()) / sizeof(Vertex3D);
    if (positions.count > max_vertices - base) fail("mesh exceeds GPU draw limits");

    MeshDrawRange range{.first_index = first_index, .texture = {}};
    fg::math::nvec4 base_color(1.0f);
    if (primitive.materialIndex) {
        const auto& material = at(asset.materials, *primitive.materialIndex, "invalid material index");
        base_color = material.pbrData.baseColorFactor;
        if (options.load_textures) {
            range.alpha_blend = material.alphaMode == fg::AlphaMode::Blend;
            if (material.alphaMode == fg::AlphaMode::Mask) {
                if (!std::isfinite(material.alphaCutoff) || material.alphaCutoff < 0) fail("invalid alpha cutoff");
                range.alpha_cutoff = material.alphaCutoff;
            }
            if (const auto& info = material.pbrData.baseColorTexture) {
                auto& cached = at(texture_indices, info->textureIndex, "invalid base-color texture index");
                if (!cached) {
                    mesh.textures.push_back(load_texture(asset, info->textureIndex));
                    cached = mesh.textures.size() - 1;
                }
                range.texture = cached;
                const auto attribute = info->texCoordIndex == 0 ? primitive.findAttribute("TEXCOORD_0")
                    : primitive.findAttribute("TEXCOORD_" + std::to_string(info->texCoordIndex));
                if (attribute == primitive.attributes.end()) fail("base-color texture needs texture coordinates");
                const auto& uv = at(asset.accessors, attribute->accessorIndex, "invalid texture coordinate accessor");
                const bool valid = uv.normalized
                    ? uv.componentType == fg::ComponentType::UnsignedByte || uv.componentType == fg::ComponentType::UnsignedShort
                    : uv.componentType == fg::ComponentType::Float;
                if (!valid || uv.type != fg::AccessorType::Vec2 || uv.count != positions.count) fail("invalid texture coordinates");
                check_accessor(asset, uv);
                mesh.texture_coordinates.resize(base + positions.count);
                visit_vectors<fg::math::fvec2>(asset, uv, [&](const auto& value, std::size_t i) {
                    if (!std::isfinite(value[0]) || !std::isfinite(value[1])) fail("nonfinite texture coordinates");
                    mesh.texture_coordinates[base + i] = {value[0], value[1]};
                });
            }
        }
    }
    if (!mesh.texture_coordinates.empty()) mesh.texture_coordinates.resize(base + positions.count);
    const auto vertex_color = [&](const auto& rgba, float alpha) {
        return Color{channel(base_color[0] * rgba[0]), channel(base_color[1] * rgba[1]),
                     channel(base_color[2] * rgba[2]), options.load_textures
                         ? channel(base_color[3] * alpha) : std::uint8_t{255}};
    };
    const Color solid = vertex_color(fg::math::fvec3(1.0f), 1.0f);
    const auto x = linear_column(world, 0), y = linear_column(world, 1);
    const auto z = linear_column(world, 2), origin = linear_column(world, 3);
    visit_vectors<fg::math::fvec3>(asset, positions, [&](const auto& value, std::size_t) {
        // Joint matrices already include the scene transform for skinned vertices.
        const Vec3 local{value[0], value[1], value[2]};
        const Vec3 p = skin ? local : x * local.x + y * local.y + z * local.z + origin;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) fail("nonfinite mesh position");
        mesh.vertices.push_back({p, solid});
    });
    std::span<Vec3> normals;
    if (options.load_normals) {
        const auto normal = primitive.findAttribute("NORMAL");
        if (normal != primitive.attributes.end()) {
            const auto& accessor = at(asset.accessors, normal->accessorIndex, "invalid normal accessor");
            if (accessor.type != fg::AccessorType::Vec3 || accessor.componentType != fg::ComponentType::Float ||
                accessor.normalized || accessor.count != positions.count) {
                fail("invalid NORMAL accessor");
            }
            check_accessor(asset, accessor);
            mesh.normals.resize(mesh.vertices.size());
            normals = std::span(mesh.normals).subspan(base);
            const auto transform = detail::normal_transform(x, y, z);
            visit_vectors<fg::math::fvec3>(asset, accessor, [&](const auto& value, std::size_t i) {
                const Vec3 n{value[0], value[1], value[2]};
                if (!detail::finite(n)) fail("nonfinite mesh normal");
                normals[i] = detail::unit_normal(skin ? n : transform.apply(n));
            });
        }
    }
    if (skin) bake_skin(std::span(mesh.vertices).subspan(base), normals, asset, primitive, *skin,
                        mesh.skin.empty() ? std::span<SkinVertex>{} : std::span(mesh.skin).subspan(base, positions.count));

    const auto color = primitive.findAttribute("COLOR_0");
    if (color != primitive.attributes.end()) {
        const auto& colors = at(asset.accessors, color->accessorIndex, "invalid color accessor");
        using enum fg::ComponentType;
        const bool valid_components = colors.normalized
            ? colors.componentType == UnsignedByte || colors.componentType == UnsignedShort
            : colors.componentType == Float;
        if (colors.count != positions.count || !valid_components ||
            (colors.type != fg::AccessorType::Vec3 && colors.type != fg::AccessorType::Vec4)) {
            fail("invalid COLOR_0 accessor");
        }
        check_accessor(asset, colors);
        if (colors.type == fg::AccessorType::Vec3) {
            fg::iterateAccessorWithIndex<fg::math::fvec3>(asset, colors, [&](const auto& value, std::size_t index) {
                mesh.vertices[base + index].color = vertex_color(value, 1.0f);
            });
        } else {
            fg::iterateAccessorWithIndex<fg::math::fvec4>(asset, colors, [&](const auto& value, std::size_t index) {
                mesh.vertices[base + index].color = vertex_color(value, value[3]);
            });
        }
    }

    const bool mirrored = !skin && fg::math::determinant(world) < 0.0f;
    const auto checked_index = [&](std::uint32_t local) {
        if (local >= positions.count) fail("mesh index outside POSITION accessor");
        const auto current = static_cast<std::uint32_t>(base + local);
        include_position(mesh.bounds, mesh.vertices[current].position);
        return current;
    };
    const auto visit_indices = [&](const auto& append) {
        if (indices) {
            fg::iterateAccessor<std::uint32_t>(asset, *indices, append, fg::DefaultBufferDataAdapter{});
        } else {
            for (std::uint32_t i = 0; i < positions.count; ++i) append(i);
        }
    };
    if (primitive.type == Triangles) {
        visit_indices([&](std::uint32_t local) { mesh.indices.push_back(checked_index(local)); });
    } else {
        const bool fan = primitive.type == TriangleFan;
        std::uint32_t first = 0, previous = 0, before_previous = 0;
        std::size_t offset = 0;
        visit_indices([&](std::uint32_t local) {
            const auto current = checked_index(local);
            if (offset == 0) first = current;
            if (offset >= 2) {
                const bool flip_strip = !fan && offset % 2 != 0;
                mesh.indices.push_back(fan ? first : (flip_strip ? previous : before_previous));
                mesh.indices.push_back(flip_strip ? before_previous : previous);
                mesh.indices.push_back(current);
            }
            before_previous = previous;
            previous = current;
            ++offset;
        });
    }
    if (mirrored) {
        for (std::size_t i = first_index; i < mesh.indices.size(); i += 3) {
            std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
        }
    }
    if (options.load_normals && (normals.empty() || std::ranges::find(normals, Vec3{}) != normals.end())) {
        add_flat_normals(mesh, base, first_index);
    }
    if (options.load_textures) {
        range.index_count = mesh.indices.size() - first_index;
        mesh.draw_ranges.push_back(range);
    }
}

struct SceneNode { std::size_t index, parent; };

void load_clips(const fg::Asset& asset, AnimatedMeshData& model, std::span<const SceneNode> order,
                const std::vector<bool>& visited, const JointMatrices& inverse) {
    const auto& skin = asset.skins.front();
    for (auto joint : skin.joints) model.joints.emplace_back(asset.nodes[joint].name);
    model.inverse_bind.resize(skin.joints.size());
    std::ranges::transform(inverse, model.inverse_bind.begin(), copy_matrix);
    JointMatrices world(asset.nodes.size());
    std::vector<fg::TRS> pose(asset.nodes.size());
    for (const auto& animation : asset.animations) {
        if (animation.channels.empty()) fail("empty animation");
        AnimationClip clip;
        clip.name = animation.name;
        clip.joint_count = skin.joints.size();
        for (auto [index, parent] : order) {
            if (const auto* trs = std::get_if<fg::TRS>(&asset.nodes[index].transform)) pose[index] = *trs;
        }
        struct Track { std::size_t node; const fg::Accessor& keys; fg::AnimationPath path; };
        std::vector<Track> tracks;
        std::size_t count = 0;
        for (const auto& channel : animation.channels) {
            const auto& sampler = at(animation.samplers, channel.samplerIndex, "invalid animation sampler");
            const auto& times = at(asset.accessors, sampler.inputAccessor, "invalid animation times");
            const auto& keys = at(asset.accessors, sampler.outputAccessor, "invalid animation values");
            const bool rotation = channel.path == fg::AnimationPath::Rotation;
            if (!channel.nodeIndex || *channel.nodeIndex >= visited.size() || !visited[*channel.nodeIndex] ||
                !std::holds_alternative<fg::TRS>(asset.nodes[*channel.nodeIndex].transform) ||
                (!rotation && channel.path != fg::AnimationPath::Translation && channel.path != fg::AnimationPath::Scale) ||
                sampler.interpolation != fg::AnimationInterpolation::Linear ||
                times.type != fg::AccessorType::Scalar || times.componentType != fg::ComponentType::Float ||
                keys.type != (rotation ? fg::AccessorType::Vec4 : fg::AccessorType::Vec3) ||
                keys.componentType != fg::ComponentType::Float || times.count < 2 || keys.count != times.count)
                fail("expected linear translation, rotation or scale keys");
            check_accessor(asset, times);
            check_accessor(asset, keys);
            if (!count) {
                count = times.count;
                clip.duration = fg::getAccessorElement<float>(asset, times, count - 1);
                if (!std::isfinite(clip.duration) || clip.duration <= 0) fail("invalid clip duration");
            }
            if (times.count != count) fail("animation tracks must have the same key count");
            fg::iterateAccessorWithIndex<float>(asset, times, [&](float time, std::size_t i) {
                const float expected = clip.duration * (static_cast<float>(i) / static_cast<float>(count - 1));
                if (!std::isfinite(time) || std::abs(time - expected) > 1e-5f)
                    fail("animation tracks must be uniformly sampled");
            });
            tracks.push_back({*channel.nodeIndex, keys, channel.path});
        }
        clip.frames.reserve(count * clip.joint_count);
        for (std::size_t frame = 0; frame < count; ++frame) {
            for (const auto& track : tracks) {
                auto& local = pose[track.node];
                if (track.path == fg::AnimationPath::Rotation) {
                    const auto q = fg::getAccessorElement<fg::math::fvec4>(asset, track.keys, frame);
                    local.rotation = fg::math::nquat(q[0], q[1], q[2], q[3]);
                } else {
                    auto& target = track.path == fg::AnimationPath::Scale ? local.scale : local.translation;
                    target = fg::getAccessorElement<fg::math::fvec3>(asset, track.keys, frame);
                }
            }
            for (auto [index, parent] : order) {
                const auto& trs = pose[index];
                const auto local = std::holds_alternative<fg::TRS>(asset.nodes[index].transform)
                    ? scale(rotate(translate(fg::math::nmat4x4(), trs.translation), trs.rotation), trs.scale)
                    : fg::getLocalTransformMatrix(asset.nodes[index]);
                world[index] = index == parent ? local : world[parent] * local;
            }
            // The bind pass validated every joint and decoded the accessor.
            // Append straight to the clip without allocating a per-key palette.
            for (std::size_t i = 0; i < skin.joints.size(); ++i) {
                const auto& joint = world[skin.joints[i]];
                clip.frames.push_back(copy_matrix(inverse.empty() ? joint : joint * inverse[i]));
            }
        }
        model.clips.push_back(std::move(clip));
    }
}

MeshData allocate_mesh(const MeshPlan& plan, const GltfOptions& options) {
    MeshData result;
    result.vertices.reserve(plan.vertex_count);
    result.indices.reserve(plan.index_count);
    if (options.load_normals) result.normals.reserve(plan.vertex_count);
    if (plan.has_uv) result.texture_coordinates.reserve(plan.vertex_count);
    if (options.load_textures) result.draw_ranges.reserve(plan.parts.size());
    const float limit = std::numeric_limits<float>::infinity();
    result.bounds = {{limit, limit, limit}, {-limit, -limit, -limit}};
    return result;
}

GltfScene static_scene(const fg::Asset& asset, const GltfOptions& options) {
    const auto& scene = at(asset.scenes, asset.defaultScene.value_or(0), "invalid glTF scene index");
    GltfScene result;
    std::vector<bool> visited(asset.nodes.size());
    std::vector<std::optional<std::size_t>> decoded(asset.meshes.size());

    const auto read_node = [&](auto&& self, std::size_t index, const fg::math::nmat4x4& parent,
                               unsigned depth) -> GltfScene::Node {
        const auto& node = at(asset.nodes, index, "invalid node index");
        if (visited[index] || depth > 256) fail("invalid or excessively deep scene hierarchy");
        visited[index] = true;
        if (node.skinIndex) fail("static scene import does not support skins");
        const auto world = fg::getTransformMatrix(node, parent);
        GltfScene::Node output{std::string(node.name), copy_matrix(world), {}, {}};
        if (node.meshIndex) {
            const auto& mesh = at(asset.meshes, *node.meshIndex, "invalid mesh index");
            auto& slot = decoded[*node.meshIndex];
            if (!slot) {
                MeshPlan plan;
                for (const auto& part : mesh.primitives) plan_primitive(plan, index, asset, part, options);
                auto data = allocate_mesh(plan, options);
                std::vector<std::optional<std::size_t>> textures(asset.textures.size());
                for (const auto& part : plan.parts)
                    append_primitive(data, asset, part, fg::math::nmat4x4{}, nullptr, options, textures);
                if (data.indices.empty()) fail("mesh contains no triangle geometry");
                if (options.load_textures) batch_materials(data);
                slot = result.meshes.size();
                result.meshes.push_back({std::string(mesh.name), std::move(data)});
            }
            output.mesh = slot;
        }
        output.children.reserve(node.children.size());
        for (auto child : node.children) output.children.push_back(self(self, child, world, depth + 1));
        return output;
    };
    for (auto index : scene.nodeIndices) {
        const auto& node = at(asset.nodes, index, "invalid node index");
        if (options.root_node.empty() || std::string_view(node.name) == options.root_node)
            result.roots.push_back(read_node(read_node, index, fg::math::nmat4x4{}, 0));
    }
    if (!options.root_node.empty() && result.roots.size() != 1) fail("expected one matching glTF scene root");
    return result;
}

MeshData flatten(const fg::Asset& asset, const GltfOptions& options, Mat4* root_transform, AnimatedMeshData* animated = nullptr) {
    if (asset.scenes.empty()) fail("file contains no glTF scene");
    const auto& scene = at(asset.scenes, asset.defaultScene.value_or(0), "invalid glTF scene index");
    struct PendingNode {
        std::size_t index;
        fg::math::nmat4x4 parent;
    };
    std::vector<PendingNode> pending;
    std::vector<SceneNode> order;
    std::vector<std::size_t> parents;
    if (animated) {
        if (asset.skins.size() != 1 || asset.skins.front().joints.size() > max_skin_joints ||
            asset.animations.empty()) fail("expected one skin with animation clips");
        parents.resize(asset.nodes.size());
    }
    for (auto index : scene.nodeIndices) {
        const auto& node = at(asset.nodes, index, "invalid node index");
        if (options.root_node.empty() || std::string_view(node.name) == options.root_node) {
            if (animated) parents[index] = index;
            pending.push_back({index, fg::math::nmat4x4{}});
        }
    }
    if (!options.root_node.empty() && pending.size() != 1) fail("expected one matching glTF scene root");
    std::optional<std::size_t> local_root;
    if (root_transform) {
        local_root = pending.front().index;
        const auto& root = asset.nodes[*local_root];
        *root_transform = copy_matrix(fg::getTransformMatrix(root));
    }
    std::vector<bool> visited(asset.nodes.size());
    JointMatrices transforms(asset.nodes.size());
    MeshPlan plan;
    while (!pending.empty()) {
        const auto [index, parent] = pending.back();
        pending.pop_back();
        const auto& node = at(asset.nodes, index, "invalid node index");
        if (visited[index]) fail("scene node hierarchy must be a tree");
        visited[index] = true;
        transforms[index] = local_root == index ? parent : fg::getTransformMatrix(node, parent);
        if (node.meshIndex) {
            const auto& mesh = at(asset.meshes, *node.meshIndex, "invalid mesh index");
            for (const auto& primitive : mesh.primitives) plan_primitive(plan, index, asset, primitive, options);
        }
        if (animated) order.push_back({index, parents[index]});
        for (auto child : node.children) {
            if (animated) at(parents, child, "invalid child") = index;
            pending.push_back({child, transforms[index]});
        }
    }

    // Traverse first so joint matrices are available even for later sibling nodes.
    std::vector<JointMatrices> palettes(asset.skins.size());
    JointMatrices inverse;
    auto result = allocate_mesh(plan, options);
    if (animated) result.skin.reserve(plan.vertex_count);
    std::vector<std::optional<std::size_t>> texture_indices(asset.textures.size());
    for (const auto& part : plan.parts) {
        const auto& node = asset.nodes[part.node];
        const JointMatrices* skin = nullptr;
        if (node.skinIndex) {
            const auto& description = at(asset.skins, *node.skinIndex, "invalid skin index");
            auto& palette = palettes[*node.skinIndex];
            if (palette.empty()) {
                palette = joint_matrices(asset, description, transforms, visited, animated ? &inverse : nullptr);
            }
            skin = &palette;
        }
        if (animated && !skin) fail("animated mesh has unskinned geometry");
        // A primitive can expand into flat-shaded corners after decoding its
        // normals. Base the next skin range on the actual output vertex count.
        if (animated) result.skin.resize(result.vertices.size() + part.positions.count);
        append_primitive(result, asset, part, transforms[part.node], skin, options, texture_indices);
    }
    if (result.indices.empty()) fail("scene contains no triangle geometry");
    if (animated) load_clips(asset, *animated, order, visited, inverse);
    if (options.load_textures) batch_materials(result);
    return result;
}
template<class Read>
auto read_file(const char* path, const GltfOptions& options, bool animated, Read read) {
    if (!path || !*path) throw std::invalid_argument("glTF path must not be empty");
    try {
        const std::filesystem::path file(path);
        auto data = GltfFile::FromPath(file);
        check(data.error());
        fg::Parser parser(fg::Extensions::KHR_materials_unlit);
        using enum fg::Category;
        constexpr auto categories = Buffers | BufferViews | Accessors | Materials | Meshes | Skins | Nodes | Scenes;
        const auto parse_options = options.load_textures
            ? fg::Options::LoadExternalBuffers | fg::Options::LoadExternalImages : fg::Options::LoadExternalBuffers;
        const auto selected = options.load_textures ? categories | Images | Textures | Samplers : categories;
        auto asset = parser.loadGltf(data.get(), std::filesystem::absolute(file).parent_path(),
                                     parse_options, animated ? selected | Animations : selected);
        check(asset.error());
        return read(asset.get());
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(std::string("loading glTF '") + path + "': " + error.what());
    }
}

MeshData load_mesh(const char* path, const GltfOptions& options, Mat4* root_transform, AnimatedMeshData* animated = nullptr) {
    return read_file(path, options, animated != nullptr, [&](const fg::Asset& asset) {
        return flatten(asset, options, root_transform, animated);
    });
}
} // namespace

GltfScene load_gltf_scene(const char* path, const GltfOptions& options) {
    return read_file(path, options, false, [&](const fg::Asset& asset) { return static_scene(asset, options); });
}

AnimatedMeshData load_animated_gltf(const char* path, bool load_textures, std::string_view root_node) {
    AnimatedMeshData result;
    result.mesh = load_mesh(path, {.load_normals = true, .load_textures = load_textures, .root_node = root_node},
                            nullptr, &result);
    return result;
}

AnimatedMesh load_animated_gltf(Renderer3D& renderer, const char* path, MeshData* bind_mesh, bool load_textures) {
    auto data = load_animated_gltf(path, load_textures);
    auto mesh = renderer.create_mesh(data.mesh);
    if (bind_mesh) *bind_mesh = std::move(data.mesh);
    return {std::move(mesh), std::move(data.joints), std::move(data.clips)};
}

static void sample_clip(const AnimationClip& clip, float seconds, std::span<Mat4> palette, bool loop) {
    const auto& [name, duration, joint_count, frames] = clip;
    if (!joint_count || palette.size() != joint_count || frames.size() / joint_count < 2 ||
        frames.size() % joint_count || !(duration > 0) || !std::isfinite(duration) || !std::isfinite(seconds))
        throw std::invalid_argument("invalid animation sample");
    if (loop) seconds = std::fmod(std::abs(seconds), duration);
    if (seconds <= 0 || seconds >= duration) {
        // Copy an exact endpoint, including when the last key differs from the first.
        const auto start = seconds <= 0 ? 0 : frames.size() - joint_count;
        std::copy_n(frames.data() + start, joint_count, palette.data());
        return;
    }
    const auto last = frames.size() / joint_count - 1;
    const float key = seconds / duration * static_cast<float>(last);
    const auto index = std::min(static_cast<std::size_t>(key), last - 1);
    const float t = key - static_cast<float>(index);
    const auto* a = frames.data() + index * joint_count;
    const auto* b = a + joint_count;
    for (std::size_t i = 0; i < joint_count; ++i) {
        for (std::size_t j = 0; j < 16; ++j) {
            const float start = a[i].values[j];
            palette[i].values[j] = start + t * (b[i].values[j] - start);
        }
    }
}

void AnimationClip::sample(float seconds, std::span<Mat4> palette) const {
    sample_clip(*this, seconds, palette, true);
}

void AnimationClip::sample_clamped(float seconds, std::span<Mat4> palette) const {
    sample_clip(*this, seconds, palette, false);
}

MeshData load_gltf(const char* path, const GltfOptions& options) {
    return load_mesh(path, options, nullptr);
}

GltfRootMesh load_gltf_root(const char* path, const GltfOptions& options) {
    if (options.root_node.empty()) throw std::invalid_argument("glTF root name must not be empty");
    Mat4 transform;
    auto mesh = load_mesh(path, options, &transform);
    return {std::move(mesh), transform};
}
} // namespace simplegl
