#include <simplegl/mesh3d.hpp>
#include "normal3d.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace simplegl {
namespace {
namespace fg = fastgltf;

[[noreturn]] void fail(std::string_view message) {
    throw std::runtime_error(std::string(message));
}

void check(fg::Error error) {
    if (error != fg::Error::None) fail(fg::getErrorMessage(error));
}

template<class Container>
const auto& at(const Container& items, std::size_t index, std::string_view message) {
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

JointMatrices joint_matrices(const fg::Asset& asset, const fg::Skin& skin,
                            const JointMatrices& world, const std::vector<bool>& visited) {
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
        fg::iterateAccessorWithIndex<fg::math::fmat4x4>(asset, bind, [&](const auto& matrix, std::size_t index) {
            if (index < result.size()) result[index] = result[index] * matrix;
        });
    }
    if (result.empty()) fail("skin contains no joints");
    return result;
}

void bake_skin(std::span<Vertex3D> vertices, std::span<Vec3> normals, const fg::Asset& asset,
               const fg::Primitive& primitive, const JointMatrices& matrices) {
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
            if (weight[j] != 0.0f) {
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

void add_flat_normals(MeshData& mesh, std::size_t base, std::size_t first_index) {
    const auto index_count = mesh.indices.size() - first_index;
    constexpr auto max_vertices = static_cast<std::size_t>(std::numeric_limits<int>::max()) / sizeof(Vertex3D);
    if (index_count > max_vertices - base) fail("flat normals exceed GPU vertex limits");
    // The glTF default is a flat normal per triangle. Separate the corners
    // so faces that originally shared an index can keep different normals.
    const auto primitive = std::span(mesh.vertices).subspan(base);
    const std::vector<Vertex3D> source(primitive.begin(), primitive.end());
    mesh.vertices.resize(base);
    mesh.normals.resize(base);
    for (std::size_t i = first_index; i < mesh.indices.size(); i += 3) {
        const Vertex3D a = source[mesh.indices[i] - base];
        const Vertex3D b = source[mesh.indices[i + 1] - base];
        const Vertex3D c = source[mesh.indices[i + 2] - base];
        const Vec3 n = detail::unit_normal(cross(b.position - a.position, c.position - a.position));
        for (std::size_t corner = 0; corner < 3; ++corner) {
            mesh.indices[i + corner] = static_cast<std::uint32_t>(mesh.vertices.size() + corner);
        }
        mesh.vertices.insert(mesh.vertices.end(), {a, b, c});
        mesh.normals.insert(mesh.normals.end(), 3, n == Vec3{} ? Vec3{0, 1, 0} : n);
    }
}

void append_primitive(MeshData& mesh, const fg::Asset& asset, const fg::Primitive& primitive,
                      const fg::math::nmat4x4& world, const JointMatrices* skin, bool load_normals) {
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
    const auto base = mesh.vertices.size();
    const auto first_index = mesh.indices.size();
    constexpr auto max_indices = static_cast<std::size_t>(std::numeric_limits<int>::max());
    if (positions.count > max_indices / sizeof(Vertex3D) - base ||
        triangle_count > (max_indices - mesh.indices.size()) / 3) fail("mesh exceeds GPU draw limits");

    fg::math::nvec4 base_color(1.0f);
    if (primitive.materialIndex) {
        base_color = at(asset.materials, *primitive.materialIndex, "invalid material index").pbrData.baseColorFactor;
    }
    const auto vertex_color = [&](const auto& rgba) {
        return Color{channel(base_color[0] * rgba[0]), channel(base_color[1] * rgba[1]),
                     channel(base_color[2] * rgba[2]), 255};
    };
    const Color solid = vertex_color(fg::math::fvec3(1.0f));
    fg::iterateAccessor<fg::math::fvec3>(asset, positions, [&](const auto& position_value) {
        const fg::math::nvec4 local(position_value[0], position_value[1], position_value[2], 1.0f);
        // Joint matrices already include the scene transform for skinned vertices.
        const auto p4 = skin ? local : world * local;
        const Vec3 p{p4[0], p4[1], p4[2]};
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) fail("nonfinite mesh position");
        mesh.vertices.push_back({p, solid});
    });
    std::span<Vec3> normals;
    if (load_normals) {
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
            const auto transform = detail::normal_transform(linear_column(world, 0), linear_column(world, 1),
                                                            linear_column(world, 2));
            fg::iterateAccessorWithIndex<fg::math::fvec3>(asset, accessor, [&](const auto& value, std::size_t i) {
                const Vec3 n{value[0], value[1], value[2]};
                if (!detail::finite(n)) fail("nonfinite mesh normal");
                normals[i] = detail::unit_normal(skin ? n : transform.apply(n));
            });
        }
    }
    if (skin) bake_skin(std::span(mesh.vertices).subspan(base), normals, asset, primitive, *skin);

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
        const auto apply_color = [&](const auto& value, std::size_t index) {
            mesh.vertices[base + index].color = vertex_color(value);
        };
        if (colors.type == fg::AccessorType::Vec3) {
            fg::iterateAccessorWithIndex<fg::math::fvec3>(asset, colors, apply_color);
        } else {
            fg::iterateAccessorWithIndex<fg::math::fvec4>(asset, colors, apply_color);
        }
    }

    const bool mirrored = !skin && fg::math::determinant(world) < 0.0f;
    std::uint32_t first = 0, previous = 0, before_previous = 0;
    std::size_t offset = 0;
    const auto emit = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        if (mirrored) std::swap(b, c);
        mesh.indices.push_back(a);
        mesh.indices.push_back(b);
        mesh.indices.push_back(c);
    };
    const auto append_index = [&](std::uint32_t local) {
        if (local >= positions.count) fail("mesh index outside POSITION accessor");
        const auto current = static_cast<std::uint32_t>(base + local);
        include_position(mesh.bounds, mesh.vertices[current].position);
        if (offset == 0) first = current;
        if (offset >= 2) {
            if (primitive.type == TriangleFan) emit(first, previous, current);
            else if (primitive.type == TriangleStrip) {
                if (offset % 2 == 0) emit(before_previous, previous, current);
                else emit(previous, before_previous, current);
            } else if (offset % 3 == 2) emit(before_previous, previous, current);
        }
        before_previous = previous;
        previous = current;
        ++offset;
    };
    if (indices) {
        fg::iterateAccessor<std::uint32_t>(asset, *indices, append_index, fg::DefaultBufferDataAdapter{});
    } else {
        for (std::uint32_t i = 0; i < positions.count; ++i) append_index(i);
    }
    if (load_normals && (normals.empty() || std::ranges::find(normals, Vec3{}) != normals.end())) {
        add_flat_normals(mesh, base, first_index);
    }
}

MeshData flatten(const fg::Asset& asset, const GltfOptions& options) {
    if (asset.scenes.empty()) fail("file contains no glTF scene");
    const auto& scene = at(asset.scenes, asset.defaultScene.value_or(0), "invalid glTF scene index");
    struct PendingNode {
        std::size_t index;
        fg::math::nmat4x4 parent;
    };
    std::vector<PendingNode> pending;
    for (auto node : scene.nodeIndices) pending.push_back({node, fg::math::nmat4x4{}});
    std::vector<bool> visited(asset.nodes.size());
    JointMatrices transforms(asset.nodes.size());
    std::vector<std::size_t> mesh_nodes;
    while (!pending.empty()) {
        const auto [index, parent] = pending.back();
        pending.pop_back();
        const auto& node = at(asset.nodes, index, "invalid node index");
        if (visited[index]) fail("scene node hierarchy must be a tree");
        visited[index] = true;
        transforms[index] = fg::getTransformMatrix(node, parent);
        if (node.meshIndex) mesh_nodes.push_back(index);
        for (auto child : node.children) pending.push_back({child, transforms[index]});
    }

    // Traverse first so joint matrices are available even for later sibling nodes.
    std::vector<JointMatrices> palettes(asset.skins.size());
    MeshData result;
    const float limit = std::numeric_limits<float>::infinity();
    result.bounds = {{limit, limit, limit}, {-limit, -limit, -limit}};
    for (auto index : mesh_nodes) {
        const auto& node = asset.nodes[index];
        const auto& mesh = at(asset.meshes, *node.meshIndex, "invalid mesh index");
        const JointMatrices* skin = nullptr;
        if (node.skinIndex) {
            const auto& description = at(asset.skins, *node.skinIndex, "invalid skin index");
            auto& palette = palettes[*node.skinIndex];
            if (palette.empty()) palette = joint_matrices(asset, description, transforms, visited);
            skin = &palette;
        }
        for (const auto& primitive : mesh.primitives) {
            append_primitive(result, asset, primitive, transforms[index], skin, options.load_normals);
        }
    }
    if (result.indices.empty()) fail("scene contains no triangle geometry");
    return result;
}
} // namespace

MeshData load_gltf(const char* path, const GltfOptions& options) {
    if (!path || !*path) throw std::invalid_argument("glTF path must not be empty");
    try {
        const std::filesystem::path file(path);
        auto data = fg::MappedGltfFile::FromPath(file);
        check(data.error());
        fg::Parser parser(fg::Extensions::KHR_materials_unlit);
        using enum fg::Category;
        constexpr auto categories = Buffers | BufferViews | Accessors | Materials | Meshes | Skins | Nodes | Scenes;
        auto asset = parser.loadGltf(data.get(), std::filesystem::absolute(file).parent_path(),
                                     fg::Options::LoadExternalBuffers, categories);
        check(asset.error());
        return flatten(asset.get(), options);
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(std::string("loading glTF '") + path + "': " + error.what());
    }
}
} // namespace simplegl
