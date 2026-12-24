#pragma once

#include <simplegl/mesh3d.hpp>

namespace simplegl {

// Static scene import keeps groups, empty markers and repeated mesh references.
// Node transforms are already in world space. Mesh vertices stay in local space.
struct GltfScene {
    struct Node {
        std::string name;
        Mat4 transform;
        std::optional<std::size_t> mesh; // Index into meshes, absent on empty nodes.
        std::vector<Node> children;
    };
    struct Mesh {
        std::string name;
        MeshData data;
    };
    std::vector<Node> roots;
    std::vector<Mesh> meshes;
};

// Parse once and decode each referenced mesh once. Use load_gltf or
// load_animated_gltf for geometry that needs a skin pose.
[[nodiscard]] GltfScene load_gltf_scene(const char* path, const GltfOptions& options = {});

} // namespace simplegl
