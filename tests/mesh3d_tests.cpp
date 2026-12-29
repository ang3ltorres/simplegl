#include <simplegl/gltf_scene.hpp>
#include <simplegl/height_field.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace simplegl;
constexpr Color red{255, 0, 0, 255};
constexpr Color blue{0, 0, 255, 255};
constexpr Color yellow{255, 255, 0, 255};

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class Exception, class Function>
void expect_throw(Function&& operation, const char* message) {
    try { std::forward<Function>(operation)(); }
    catch (const Exception&) { return; }
    throw std::runtime_error(message);
}
bool near(float a, float b) { return std::abs(a - b) < 1e-4f; }

std::array<float, 4> transform(const Mat4& matrix, std::array<float, 4> point) {
    std::array<float, 4> result{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) result[row] += matrix.values[column * 4 + row] * point[column];
    }
    return result;
}

void height_field() {
    expect_throw<std::invalid_argument>([] { HeightField({},2,2,1,{1,2,3}); }, "sample count");
    expect_throw<std::invalid_argument>([] { HeightField({},2,2,0,{1,2,3,4}); }, "cell size");
    HeightField hill({-1,2,3},3,2,2,{4,0,0, 0,4,0});
    expect(near(hill.height(0,4),6) && near(hill.height(0,3),4), "triangle interpolation");
    expect(near(hill.height(4,6),2), "height clamps at edge");
    const auto mesh = hill.mesh();
    expect(mesh.vertices.size()==6 && mesh.indices.size()==12, "indexed height field");
    expect(mesh.bounds.min==Vec3{-1,2,3} && mesh.bounds.max==Vec3{3,6,5}, "height bounds");
    expect(near(hill.cast_ray({0,10,4},{0,-8,0}).value_or(-1),.5f), "vertical ray");
    expect(near(hill.cast_ray({-1,5,5},{2,0,-2}).value_or(-1),.375f), "first diagonal hit");
    expect(near(hill.cast_ray({1,5,3},{-2,0,2}).value_or(-1),.375f), "reverse hit");
    expect(near(hill.cast_ray({-3,4,3},{6,0,0}).value_or(-1),.5f), "ray enters grid");
    expect(!hill.cast_ray({4,10,5},{0,-8,0}), "reject outside grid");
    expect(!hill.cast_ray({0,8,4},{0,-1,0}), "reject short ray");
    expect(hill.cast_ray({3,2,5},{}) == 0.f, "touch at corner");
}

void math_and_loader() {
    const auto translated = transform(translation({2, 3, 4}) * scaling({2, 2, 2}), {1, 1, 1, 1});
    expect(near(translated[0], 4) && near(translated[1], 5) && near(translated[2], 6), "column-major matrix composition");
    const auto rotated = transform(rotation_y(std::numbers::pi_v<float> / 2), {1, 0, 0, 1});
    expect(near(rotated[0], 0) && near(rotated[2], -1), "right-handed Y rotation");
    const auto view = transform(look_at({0, 0, 5}, {0, 0, 0}), {0, 0, 0, 1});
    expect(near(view[2], -5), "look-at camera translation");
    const auto projection = perspective(1.0f, 1.5f, 0.1f, 100);
    const auto front = transform(projection, {0, 0, -0.1f, 1});
    const auto back = transform(projection, {0, 0, -100, 1});
    expect(near(front[2] / front[3], -1) && near(back[2] / back[3], 1), "GLES near/far clipping depth");
    expect_throw<std::invalid_argument>([] { (void)perspective(0, 1, 1, 10); }, "zero FOV validation");
    expect_throw<std::invalid_argument>([] { (void)look_at({}, {}); }, "degenerate camera validation");
    const auto cube = load_gltf(SIMPLEGL_SCENE_ASSETS "/cube.glb");
    expect(cube.indices.size() == 36 && cube.vertices.size() == 24, "GLB indexed triangles");
    expect(cube.bounds.min == Vec3{-0.5f, -0.5f, -0.5f} && cube.bounds.max == Vec3{0.5f, 0.5f, 0.5f},
           "GLB mesh bounds");
    expect(cube.vertices.front().color != cube.vertices.back().color, "GLB normalized vertex colors");
    const auto lit_cube = load_gltf(SIMPLEGL_SCENE_ASSETS "/cube.glb", {.load_normals = true});
    expect(cube.normals.empty() && lit_cube.vertices.size() == 36 && lit_cube.normals.size() == 36,
           "normal import is optional and splits corners for flat faces");
    const auto a = lit_cube.vertices[0].position;
    const auto b = lit_cube.vertices[1].position;
    const auto c = lit_cube.vertices[2].position;
    expect(dot(lit_cube.normals[0], cross(b - a, c - a)) > 0 &&
           lit_cube.normals[0] == lit_cube.normals[1] && lit_cube.normals[1] == lit_cube.normals[2],
           "generated flat normals follow triangle winding");
    const auto groups = load_gltf_scene(SIMPLEGL_GLTF_FIXTURES "/gltf/instances.gltf");
    expect(groups.roots.size() == 1 && groups.roots[0].name == "Group" &&
           groups.meshes.size() == 1 && groups.meshes[0].name == "Panel", "static scene and shared geometry");
    const auto& children = groups.roots[0].children;
    expect(children.size() == 3 && children[0].mesh == 0 && children[1].mesh == 0 &&
           groups.meshes[0].data.bounds.max == Vec3{1,1,0}, "instances preserve local coordinates");
    expect(children[1].transform.values == translation({7,2,0}).values &&
           !children[2].mesh && children[2].transform.values == (translation({4,2,0}) * scaling({2,3,4})).values,
           "parent transforms and empty markers survive import");
    expect_throw<std::runtime_error>([] { (void)load_gltf_scene(SIMPLEGL_GLTF_FIXTURES "/gltf/scale.gltf"); },
                                     "static scene import rejects skinning");
    const auto strip = load_gltf(SIMPLEGL_GLTF_FIXTURES "/gltf/strip.gltf");
    expect(strip.vertices.size() == 4 && strip.indices == std::vector<std::uint32_t>{0, 2, 1, 2, 3, 1},
           "external buffer, nonindexed triangle strip and mirrored winding");
    expect(strip.bounds.min == Vec3{2, 2, 0} && strip.bounds.max == Vec3{4, 3, 0},
           "default scene and nested node transforms");
    expect(strip.vertices.front().color == Color{128, 128, 0, 255}, "vertex and material colors multiply");
    expect_throw<std::runtime_error>([] { (void)load_gltf(SIMPLEGL_GLTF_FIXTURES "/gltf/broken.gltf"); }, "malformed glTF");
    expect_throw<std::runtime_error>([] { (void)load_gltf(SIMPLEGL_GLTF_FIXTURES "/missing.glb"); }, "missing GLB");
    expect_throw<std::invalid_argument>([] { (void)load_gltf(nullptr); }, "null glTF path");
    const auto rig = load_animated_gltf(SIMPLEGL_GLTF_FIXTURES "/gltf/skinned_normals.gltf", true);
    expect(rig.mesh.skin.size() == 12 && rig.mesh.draw_ranges.size() == 2 && rig.joints.size() == 2 &&
           !rig.clips.empty() && rig.clips.front().joint_count == 2, "CPU animation import works before renderer creation");
    expect(rig.inverse_bind.size() == 2 && rig.inverse_bind[0].values == translation({-2, 0, -4}).values &&
           rig.inverse_bind[1].values == translation({-2, -1, -4}).values, "inverse bind follows joint order");
    const auto& keys = rig.clips.front().frames;
    expect(keys.size() == 4 && keys[0].values == Mat4{}.values && keys[1].values == Mat4{}.values &&
           keys[2].values == Mat4{}.values && keys[3].values == translation({0, 1, 0}).values,
           "each key cancels the parent and child bind offsets before lifting the panel");
    expect_throw<std::runtime_error>([] { (void)load_animated_gltf(SIMPLEGL_GLTF_FIXTURES "/gltf/strip.gltf"); },
                                     "static scene is not an animated rig");
    const auto part = load_animated_gltf(SIMPLEGL_GLTF_FIXTURES "/gltf/scale.gltf", false, "Rig");
    expect(part.inverse_bind.size() == 1 && part.inverse_bind[0].values == Mat4{}.values,
           "omitted inverse bind defaults to identity");
    expect(part.joints.size() == 1 && part.joints[0] == "Slide" && !part.mesh.skin.empty(),
           "select a complete animated subtree");
    expect_throw<std::runtime_error>([] {
        (void)load_animated_gltf(SIMPLEGL_GLTF_FIXTURES "/gltf/scale.gltf", false, "Pivot");
    }, "selected root must contain animated geometry");
    std::puts("PASS 3D math, GLB, glTF external buffers, scene transforms, winding, colors, and input errors");
}

MeshData triangle(float depth, Color color) {
    return {{{{-0.9f, -0.9f, depth}, color}, {{0.9f, -0.9f, depth}, color}, {{0, 0.9f, depth}, color}},
            {0, 1, 2}, {}};
}
WindowOptions options() {
    return {.title = "simplegl 3D tests", .size = {64, 64}, .vsync = false, .hidden = true, .depth_buffer = true};
}
Color pixel(const std::vector<Color>& image, int x, int y) { return image[static_cast<std::size_t>(y * 64 + x)]; }
void color_is(Color actual, Color expected, const char* message) {
    expect(std::abs(static_cast<int>(actual.r) - expected.r) <= 1 &&
           std::abs(static_cast<int>(actual.g) - expected.g) <= 1 &&
           std::abs(static_cast<int>(actual.b) - expected.b) <= 1, message);
}

void phong_gouraud() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    {
        const auto animated = load_animated_gltf(scene, SIMPLEGL_GLTF_FIXTURES "/gltf/scale.gltf");
        expect(animated.clips.size() == 1 && animated.joints.size() == 1, "one animated joint");
        std::array<Mat4, 1> sample;
        animated.clips.front().sample(0.5f, sample);
        const auto point = transform(sample[0], {2, 3, 4, 1});
        expect(near(point[0], 3.25f) && near(point[1], 3) && near(point[2], 4),
               "glTF scale and translation tracks share the same joint and timeline");
    }
    {
        // Two indexed quads. One lacks normals, the other has a zero normal.
        // Each new triangle corner must inherit the original joint indices and weights.
        MeshData bind;
        const auto quad = load_animated_gltf(scene, SIMPLEGL_GLTF_FIXTURES "/gltf/skinned_normals.gltf", &bind, true);
        expect(bind.draw_ranges.size() == 2 && !bind.draw_ranges[0].alpha_blend && bind.draw_ranges[1].alpha_blend,
               "glTF keeps the transparent range after opaque geometry");
        expect(quad.joints.size() == 2 && bind.vertices.size() == 12 && bind.skin.size() == 12 &&
               bind.normals.size() == 12, "flat normals expand all skin attributes");
        constexpr unsigned joints[]{0, 1, 0, 0, 1, 1};
        for (std::size_t i = 0; i < bind.skin.size(); ++i) {
            const auto& weight = bind.skin[i];
            expect(weight.joints[0] == joints[i % 6], "expanded corner follows its source joint");
            expect(near(weight.weights[1], i % 6 == 2 ? 1.f / 3.f : 0.f), "expanded corner retains blended weights");
        }
    }
    auto data = triangle(0, {});
    data.normals = {{1, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    const auto gradient = scene.create_mesh(data);
    expect(gradient.gpu_bytes() == 66, "normal upload adds four bytes per vertex");

    std::vector<Color> pixels(64 * 64);
    PhongLighting light{.toward_light = {0, 0, 1}, .ambient = 0.1f, .diffuse = 0.8f, .specular = 0};
    renderer.begin();
    scene.draw_lit(gradient, {}, {}, {0, 0, 100}, light);
    renderer.read_pixels(pixels);
    const auto middle = pixel(pixels, 32, 32);
    expect(middle.r >= 124 && middle.r <= 128 && middle.r == middle.g && middle.g == middle.b,
           "Gouraud interpolates lit vertex colors instead of normals");
    renderer.end();

    renderer.begin();
    scene.draw_lit(gradient, {}, {}, {0,0,100}, light, {}, false, {}, {}, 0.5f);
    renderer.read_pixels(pixels);
    int visible = 0;
    for (int y = 30; y < 34; ++y)
        for (int x = 30; x < 34; ++x)
            if (pixel(pixels,x,y).r) ++visible;
    expect(visible == 8, "half dissolve must cover eight of sixteen samples");
    renderer.end();

    data = triangle(0, {0, 0, 0, 255});
    data.normals.assign(3, Vec3{0, 0, 1});
    const auto smooth = scene.create_mesh(data);
    light.ambient = light.diffuse = 0;
    light.specular = 0.6f;
    renderer.begin();
    scene.draw_lit(smooth, {}, {}, {0, 0, 100}, light);
    renderer.read_pixels(pixels);
    color_is(pixel(pixels, 32, 32), {153, 153, 153, 255}, "specular highlight is independent of albedo");
    renderer.end();

    data = triangle(0, {});
    data.normals.assign(3, Vec3{1, 0, 1});
    const auto tilted = scene.create_mesh(data);
    light.diffuse = 1;
    light.specular = 0;
    renderer.begin();
    scene.draw_lit(tilted, scaling({-0.5f, 1, 2}), {}, {0, 0, 100}, light, {}, true);
    renderer.read_pixels(pixels);
    color_is(pixel(pixels, 32, 32), {62, 62, 62, 255},
             "lit normals use inverse transpose under mirrored nonuniform scale");
    renderer.end();
    std::puts("PASS Gouraud interpolation, Phong specular, packed normals, and transformed normals");
}

void lighting_changes() {
    Renderer renderer(options());
    Renderer3D left(renderer), right(renderer);
    auto data = triangle(0, {});
    data.normals.assign(3, Vec3{0,0,1});
    const auto mesh = left.create_mesh(data);
    const auto scale = scaling({.4f,.4f,1});
    const auto a = translation({-.5f,0,0}) * scale;
    const auto b = translation({ .5f,0,0}) * scale;
    const PhongLighting flat{.ambient=1, .diffuse=0, .specular=0};
    const DistanceFog fog{blue, 2, 3};
    const Vec3 far_eye{0,0,6};
    std::vector<Color> image(64*64);
    const auto check = [&](Color first, Color second) {
        renderer.read_pixels(image);
        color_is(pixel(image,16,32), first, "left light, fog and program");
        color_is(pixel(image,48,32), second, "right light, fog and program");
        renderer.end();
    };

    // The same device can host two sets of shaders. Switching back to a
    // previous program must retain its uniforms, including disabled fog.
    for (int i=0; i<2; ++i) {
        renderer.begin();
        left.draw_lit(mesh, a, {}, far_eye, flat, red, false, fog);
        right.draw_lit(mesh, b, {}, far_eye, flat, red);
        check(blue, red);
    }
    renderer.begin();
    left.draw_lit(mesh, a, {}, {0,0,1}, flat, red, false, fog);
    left.draw_lit(mesh, b, {}, far_eye, flat, red, false, fog);
    check(red, blue);
    renderer.begin();
    left.draw_lit(mesh, a, {}, far_eye, flat, red);
    auto dim = flat;
    dim.ambient = .5f;
    left.draw_lit(mesh, b, {}, far_eye, dim, red);
    check(red, {128,0,0,255});
}

void animated_triangle() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    auto data = triangle(0, red);
    data.normals.assign(3, Vec3{0, 0, 1});
    data.skin.assign(3, SkinVertex{{0, 1, 0, 0}, {0.5f, 0.5f, 0, 0}});
    const auto mesh = scene.create_mesh(data);
    AnimationClip clip{"slide", 1, 2, {{}, {}, {}, translation({8, 0, 0})}};
    std::array<Mat4, 2> pose;
    clip.sample_clamped(-0.1f, pose);
    expect(pose[1].values == clip.frames[1].values, "negative time holds the first key");
    clip.sample_clamped(0.25f, pose);
    expect(near(pose[1].values[12], 2), "one-shot keys interpolate");
    for (float time : {1.f, 1.5f, 20.f}) {
        clip.sample_clamped(time, pose);
        expect(pose[1].values == clip.frames.back().values, "one-shot holds the last key");
    }
    expect_throw<std::invalid_argument>([&] { clip.sample_clamped(1.f, {}); }, "endpoint requires a full palette");
    expect_throw<std::invalid_argument>([&] { clip.sample_clamped(NAN, pose); }, "invalid one-shot time");
    clip.sample(1.f, pose);
    expect(pose[1].values == clip.frames[1].values, "loop wraps at duration");
    clip.sample(1.5f, pose);
    expect(near(pose[1].values[12], 4), "skin keys interpolate and loop");
    const PhongLighting light{.ambient = 1, .diffuse = 0, .specular = 0};
    std::vector<Color> pixels(64 * 64);
    renderer.begin();
    expect_throw<std::invalid_argument>([&] { scene.draw_lit(mesh, {}, {}, {}); }, "missing palette");
    scene.draw_lit(mesh, translation({-2, 0, 0}), {}, {0, 0, 1}, light, {}, false, {}, pose);
    scene.draw_lit(mesh, translation({3, 0, 0}), {}, {0, 0, 1}, light, {}, false, {}, pose);
    expect(renderer.stats().draw_calls == 1, "skin bounds cull only the offscreen triangle");
    renderer.read_pixels(pixels);
    color_is(pixel(pixels, 32, 32), red, "weighted joints move the triangle into view");
    renderer.end();

    const auto first = data.vertices[0].position;
    data.skin[2].joints[1] = 2;
    expect_throw<std::invalid_argument>([&] { bake_pose(data, pose); }, "missing joint while baking");
    expect(data.vertices[0].position == first && data.skin.size() == 3, "failed bake preserves input");
    data.skin[2] = data.skin[0];
    auto bent = data;
    bake_pose(data, pose);
    expect(data.skin.empty() && near(data.bounds.min.x, 1.1f) && near(data.bounds.max.x, 2.9f),
           "baked triangle bounds");
    const auto frozen = scene.create_mesh(data);
    expect(frozen.gpu_bytes() < mesh.gpu_bytes(), "baked mesh drops skin stream");
    renderer.begin();
    scene.draw_lit(frozen, translation({-2, 0, 0}), {}, {0, 0, 1}, light);
    std::vector<Color> result(pixels.size());
    renderer.read_pixels(result);
    renderer.end();
    for (std::size_t i = 0; i < pixels.size(); ++i)
        color_is(result[i], pixels[i], "baked and GPU-skinned triangles agree");

    pose[1] = rotation_y(1.57079633f);
    bake_pose(bent, pose);
    const auto n = bent.normals.front();
    expect(near(n.x, .70710678f) && near(n.z, .70710678f), "weights blend normals before normalization");
    expect_throw<std::invalid_argument>([&] { bake_pose(bent, pose); }, "cannot bake twice");
}

void lit_instances() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    auto data = triangle(0, {255,255,255,255});
    data.normals.assign(3, Vec3{0,0,1});
    const auto rigid = scene.create_mesh(data);
    data.skin.assign(3, SkinVertex{{0,1}, {.5f,.5f}});
    const auto skinned = scene.create_mesh(data);
    data.skin.assign(3, SkinVertex{{1}, {1}});
    const auto single = scene.create_mesh(data);
    data.skin.assign(3, SkinVertex{{0,1,2,3}, {.25f,.25f,.25f,.25f}});
    const auto four = scene.create_mesh(data);
    expect(single.gpu_bytes()==rigid.gpu_bytes(), "rigid joints reuse the normal stride");
    expect(skinned.gpu_bytes()<four.gpu_bytes(), "two influences use a compact layout");
    const PhongLighting light{.ambient = 1, .diffuse = 0, .specular = 0};
    const Mat4 small = scaling({.4f,.4f,1});
    const Vec3 eye{0,0,1};
    std::array<LitInstance,3> copies{{
        {translation({-.5f,0,0})*small, red},
        {translation({4,0,0})*small, yellow},
        {translation({.5f,0,0})*small, blue}
    }};
    std::vector<Color> image(64*64);
    const std::array<UnlitInstance,3> layers{{
        {small,blue}, {translation({4,0,0}),yellow}, {small,{255,0,0,128}}
    }};
    renderer.begin();
    scene.draw_instances(rigid,layers,false,Blend::alpha);
    renderer.read_pixels(image);
    color_is(pixel(image,32,32),{128,0,127,255},"unlit copies preserve alpha order");
    expect(renderer.stats().draw_calls==1 && renderer.stats().triangles==2, "batch visible unlit copies");
    renderer.end();
    expect_throw<std::logic_error>([&] { scene.draw_lit_instances(rigid,copies,{},eye); }, "instances need a frame");
    renderer.begin();
    scene.draw_lit_instances(rigid,copies,{},eye,light,true);
    renderer.read_pixels(image);
    color_is(pixel(image,16,32),red,"instance tint left");
    color_is(pixel(image,48,32),blue,"instance tint right");
    expect(renderer.stats().draw_calls==1 && renderer.stats().triangles==2, "batch skips offscreen copies");
    renderer.end();

    renderer.begin();
    copies[0].dissolve = .5f;
    copies[2].dissolve = 1.f;
    scene.draw_lit_instances(rigid,copies,{},eye,light,true);
    renderer.read_pixels(image);
    expect(renderer.stats().draw_calls==1, "different coverage in one draw");
    const auto coverage = image;
    renderer.end();

    renderer.begin();
    for (const auto& item : copies)
        scene.draw_lit(rigid,item.model,{},eye,light,item.tint,true,{},{},item.dissolve);
    renderer.read_pixels(image);
    expect(coverage == image, "instanced dissolve matches single draws including fully hidden copies");
    renderer.end();

    renderer.begin();
    copies[0].dissolve = -1;
    expect_throw<std::invalid_argument>([&] {
        scene.draw_lit_instances(rigid,copies,{},eye,light,true);
    }, "negative instance dissolve");
    copies[0].dissolve = copies[2].dissolve = 0;
    copies[2].model = copies[2].model * scaling({-1,1,1});
    scene.draw_lit_instances(rigid,copies,{},eye,light,true);
    renderer.read_pixels(image);
    color_is(pixel(image,48,32),blue,"mirrored instance winding");
    expect(renderer.stats().draw_calls==2, "split mirrored winding");
    renderer.end();

    renderer.begin();
    copies[0].model = copies[2].model = small;
    std::array<Mat4,6> poses{};
    poses[1] = translation({-2.5f,0,0});
    poses[5] = translation({2.5f,0,0});
    expect_throw<std::invalid_argument>([&] { scene.draw_lit_instances(skinned,copies,{},eye); }, "missing poses");
    expect_throw<std::invalid_argument>([&] {
        scene.draw_lit_instances(skinned,copies,{},eye,light,false,{},std::span(poses).first(5));
    }, "truncated poses");
    scene.draw_lit_instances(skinned,copies,{},eye,light,false,{},poses);
    renderer.read_pixels(image);
    color_is(pixel(image,16,32),red,"first skinned pose");
    color_is(pixel(image,48,32),blue,"pose following a culled instance");
    expect(renderer.stats().draw_calls==1 && renderer.stats().triangles==2, "independent palettes");
    renderer.end();

    renderer.begin();
    poses[1] = translation({-1.25f,0,0});
    poses[5] = translation({1.25f,0,0});
    scene.draw_lit_instances(single,copies,{},eye,light,false,{},poses);
    renderer.read_pixels(image);
    color_is(pixel(image,16,32),red,"rigid joint index from packed normal");
    color_is(pixel(image,48,32),blue,"rigid joint index in second pose");
    renderer.end();

    renderer.begin();
    std::array<Mat4,4> weights{};
    weights[3] = translation({5,0,0});
    scene.draw_lit(four,small,{},eye,light,yellow,false,{},weights);
    renderer.read_pixels(image);
    color_is(pixel(image,48,32),yellow,"fourth weight contributes to the full layout");
    renderer.end();

    renderer.begin();
    std::array<LitInstance,100> crowd{};
    scene.draw_lit_instances(rigid,crowd,{},eye,light);
    expect(renderer.stats().draw_calls>1 && renderer.stats().draw_calls<100 &&
           renderer.stats().triangles==100, "bounded instance stream retains every copy");
    renderer.end();

    // Even the largest stream splits fourteen 48-joint poses. Read the
    // final joint of the last copy to catch offsets across the split.
    data.skin.assign(3, SkinVertex{{max_skin_joints-1}, {1}});
    const auto last_joint = scene.create_mesh(data);
    std::array<LitInstance,14> actors{};
    std::vector<Mat4> bones(actors.size()*max_skin_joints);
    for (std::size_t i=0; i<actors.size(); ++i) {
        actors[i] = {small, red};
        bones[(i+1)*max_skin_joints-1] = translation({-1.25f,0,0});
    }
    actors.back().tint = blue;
    bones.back() = translation({1.25f,0,0});
    renderer.begin();
    scene.draw_lit_instances(last_joint,actors,{},eye,light,false,{},bones);
    renderer.read_pixels(image);
    color_is(pixel(image,16,32),red,"first large palette");
    color_is(pixel(image,48,32),blue,"last large palette after flush");
    expect(renderer.stats().draw_calls>1 && renderer.stats().triangles==actors.size(),
           "all large palettes fit across batches");
    renderer.end();
}

void glass_material() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    auto data = triangle(0.5f, blue);
    const auto glass = triangle(-0.5f, {255, 0, 0, 128});
    data.vertices.insert(data.vertices.end(), glass.vertices.begin(), glass.vertices.end());
    data.normals.assign(6, {0, 0, 1});
    data.indices.insert(data.indices.end(), {3, 4, 5});
    data.draw_ranges = {{0, 3, {}}, {3, 3, {}, -1, true}};
    const auto mesh = scene.create_mesh(data);
    const auto middle = scene.create_mesh(triangle(0, yellow));
    std::vector<Color> image(64 * 64);
    const PhongLighting light{.ambient = 1, .diffuse = 0, .specular = 0};
    for (bool lit : {false, true}) {
        renderer.begin();
        if (lit) scene.draw_lit(mesh, {}, {}, {0, 0, 1}, light);
        else scene.draw(mesh, {});
        renderer.read_pixels(image);
        color_is(pixel(image, 32, 32), {128, 0, 127}, "glass composites over its backing");
        scene.draw(middle, {});
        renderer.read_pixels(image);
        color_is(pixel(image, 32, 32), yellow, "glass leaves depth writable by subsequent solids");
        renderer.end();
    }
}

void depth_and_pipeline() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    auto front = scene.create_mesh(triangle(-0.5f, red));
    auto back = scene.create_mesh(triangle(0.5f, blue));
    expect(front.triangle_count() == 1 && front.gpu_bytes() == 54, "compact vertex and uint16 index storage");
    std::vector<Color> image(64 * 64);
    renderer.begin();
    scene.draw(front, {});
    scene.draw(back, {}); // A later far triangle must not overwrite the near triangle.
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), red, "depth occlusion beats submission order");
    expect(renderer.stats().triangles == 2 && renderer.stats().draw_calls == 2, "3D frame statistics");
    renderer.end();

    renderer.begin();
    scene.draw(back, {});
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), blue, "depth is cleared each frame");
    renderer.end();

    renderer.begin();
    scene.draw(back, {});
    renderer.fill_rect({0, 0, 8, 8}, yellow);
    scene.draw(front, {}, {128, 255, 255, 255}); // 3D -> 2D -> 3D must restore the mesh pipeline.
    renderer.fill_rect({28, 28, 8, 8}, {}); // And the overlay must bypass 3D depth.
    renderer.read_pixels(image);
    color_is(pixel(image, 2, 2), yellow, "pending 2D draw is submitted before next mesh");
    color_is(pixel(image, 32, 32), {}, "2D overlay ignores mesh depth");
    color_is(pixel(image, 32, 45), {128, 0, 0, 255}, "3D tint and pipeline reactivation");
    renderer.end();

    renderer.begin();
    scene.draw(back, {});
    scene.draw(front, {}, {255,255,255,128}, false, Blend::alpha);
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), {128,0,127,255}, "3D alpha overlay");
    scene.draw(front, {}, {255,255,255,64}, false, Blend::additive);
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), {192,0,127,255}, "glow reads depth without writing it");
    renderer.clear_depth();
    scene.draw(back, {}, {}, false, Blend::additive);
    scene.draw(front, {});
    scene.draw(back, {}, {}, false, Blend::additive);
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), red, "opaque depth occludes glow");
    renderer.fill_rect({0, 0, 64, 64}, yellow);
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), yellow, "2D blending restored after glow");
    renderer.end();

    renderer.set_clip(PixelRect{0, 0, 4, 4});
    renderer.begin();
    scene.draw(front, {});
    renderer.fill_rect({0, 0, 64, 64}, yellow);
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), red, "2D clip does not clip full-frame 3D draws");
    color_is(pixel(image, 1, 1), yellow, "2D clip restored after 3D");

    renderer.clear_depth();
    renderer.fill_rect({0, 0, 64, 64}, blue);
    renderer.read_pixels(image);
    color_is(pixel(image, 1, 1), blue, "sprite pass resumes after a depth clear");
    color_is(pixel(image, 32, 32), red, "depth clear preserves the requested clip");

    // Uploading a mesh replaces buffer bindings even before the mesh draws.
    const auto upload = scene.create_mesh(triangle(0.f, blue));
    renderer.fill_rect({0, 0, 64, 64}, yellow);
    renderer.read_pixels(image);
    color_is(pixel(image, 1, 1), yellow, "sprite buffer restored after mesh upload");
    scene.draw(upload, {});
    renderer.end();
    renderer.set_clip(std::nullopt);

    auto reversed = triangle(-0.5f, red);
    reversed.indices = {0, 2, 1};
    auto back_face = scene.create_mesh(reversed);
    renderer.begin();
    scene.draw(back_face, {}, {}, true);
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), {0, 0, 0, 255}, "back-face culling");
    scene.draw(back_face, {});
    renderer.read_pixels(image);
    color_is(pixel(image, 32, 32), red, "optional two-sided rendering");
    renderer.end();
    expect_throw<std::logic_error>([&] { scene.draw(front, {}); }, "mesh draw requires an active frame");

    MeshData wide;
    wide.vertices.resize(65537);
    wide.indices = {0, 1, 65536};
    auto large_indices = scene.create_mesh(wide);
    expect(large_indices.gpu_bytes() == wide.vertices.size() * 16 + 12, "uint32 indices when needed");
    auto invalid = triangle(0, red);
    invalid.indices[0] = 99;
    expect_throw<std::invalid_argument>([&] { (void)scene.create_mesh(invalid); }, "mesh index validation");
    invalid = triangle(0, red);
    invalid.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
    expect_throw<std::invalid_argument>([&] { (void)scene.create_mesh(invalid); }, "nonfinite position validation");
    expect_throw<std::invalid_argument>([&] { (void)scene.create_mesh({}); }, "empty mesh validation");
    auto moved = std::move(front);
    expect(moved && !front && front.gpu_bytes() == 0, "move-only GPU mesh ownership");
    {
        Renderer other(options());
        Renderer3D other_scene(other);
        other.begin();
        expect_throw<std::invalid_argument>([&] { other_scene.draw(moved, {}); }, "foreign-context mesh");
        other.end();
    }
    Mesh3D survivor;
    {
        Renderer temporary(options());
        Renderer3D temporary_scene(temporary);
        survivor = temporary_scene.create_mesh(triangle(0, red));
    }
    survivor = {}; // Context stays alive until the mesh's GPU buffers are freed.
    {
        Renderer flat({.size = {32, 32}, .vsync = false, .hidden = true});
        Renderer3D offscreen_scene(flat);
        const auto near_mesh = offscreen_scene.create_mesh(triangle(-0.5f, red));
        const auto far_mesh = offscreen_scene.create_mesh(triangle(0.5f, blue));
        auto target = flat.create_render_texture({32, 16}, {.depth_buffer = true});
        auto no_depth = flat.create_render_texture({32, 16});
        std::vector<Color> offscreen_pixels(32 * 16);
        flat.begin();
        expect_throw<std::logic_error>([&] { offscreen_scene.draw(near_mesh, {}); }, "window depth-buffer opt-in required");
        flat.set_target(target);
        flat.clear();
        offscreen_scene.draw(near_mesh, {});
        offscreen_scene.draw(far_mesh, {});
        flat.fill_rect({0, 0, 4, 4}, yellow);
        flat.read_pixels(offscreen_pixels);
        color_is(offscreen_pixels[8 * 32 + 16], red, "offscreen depth and non-square viewport");
        color_is(offscreen_pixels[1 * 32 + 1], yellow, "offscreen 2D overlay after mesh");
        flat.set_target(no_depth);
        expect_throw<std::logic_error>([&] { offscreen_scene.draw(near_mesh, {}); }, "render texture depth-buffer opt-in required");
        flat.set_target(target);
        flat.clear();
        offscreen_scene.draw(far_mesh, {});
        flat.read_pixels(offscreen_pixels);
        color_is(offscreen_pixels[8 * 32 + 16], blue, "offscreen clear resets depth");
        flat.reset_target();
        flat.draw(target.texture(), {0, 0, 32, 16});
        flat.end();
        expect(target.has_depth(), "offscreen depth attachment present");
    }
    std::puts("PASS 3D depth, clipping, 2D interop, culling, GPU storage, moves, and context lifetimes");
}

void frustum_culling() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    auto data = triangle(0, red);
    data.normals.assign(3, Vec3{0, 0, 1});
    const auto mesh = scene.create_mesh(data);
    const auto behind = translation({0, 0, 2});
    expect_throw<std::logic_error>([&] { scene.draw(mesh, behind); }, "culled draws still require a frame");
    renderer.begin();
    renderer.fill_rect({0, 0, 2, 2}, yellow);
    for (const auto axis : {Vec3{2, 0, 0}, Vec3{0, 2, 0}, Vec3{0, 0, 2}}) {
        scene.draw(mesh, translation(axis));
        scene.draw(mesh, translation(axis * -1));
    }
    const auto projection = perspective(1.0f, 1.0f, 0.1f, 10);
    scene.draw_lit(mesh, behind, projection, {});
    expect(renderer.stats().draw_calls == 0, "offscreen draws skip submission and preserve pending 2D batch");
    scene.draw(mesh, translation({1.5f, 0, 0}));
    expect(renderer.stats().draw_calls == 2 && renderer.stats().triangles == 1, "partially visible triangle retained");
    renderer.end();

    // The first range lies outside the view. Its cutout must not affect the visible range.
    data.bounds = {{20, 20, 20}, {21, 21, 21}};
    for (auto vertex : triangle(0, blue).vertices) {
        vertex.position.x += 4;
        data.vertices.push_back(vertex);
    }
    data.normals.clear();
    data.indices = {3, 4, 5, 0, 1, 2};
    data.draw_ranges = {{0, 3, {}, 2}, {3, 3, {}, -1}};
    const auto split = scene.create_mesh(data);
    renderer.begin();
    scene.draw(split, {});
    std::vector<Color> pixels(64 * 64);
    renderer.read_pixels(pixels);
    expect(renderer.stats().triangles == 1 && renderer.stats().draw_calls == 1, "cull individual material ranges");
    color_is(pixel(pixels, 32, 32), red, "visible range uses indexed bounds and its own material");
    auto target = renderer.create_render_texture({16, 16}, {.depth_buffer = true});
    renderer.set_target(target);
    renderer.clear();
    scene.draw(split, {});
    pixels.resize(16 * 16);
    renderer.read_pixels(pixels);
    color_is(pixels[8 * 16 + 8], red, "3D viewport follows target switch without intervening 2D commands");
    renderer.end();

    data.indices = {0,1,2, 0,1,2, 3,4,5, 0,1,2, 0,1,2};
    data.draw_ranges = {{0,3,{}}, {3,3,{}}, {6,3,{}}, {9,3,{}}, {12,3,{},.5f}};
    const auto chunks = scene.create_mesh(data);
    renderer.begin();
    scene.draw(chunks, {});
    expect(renderer.stats().triangles == 4 && renderer.stats().draw_calls == 3,
           "merge visible neighbors without crossing a culled gap or a material change");
    renderer.end();
}

void textured_cutout() {
    Renderer renderer(options());
    Renderer3D scene(renderer);
    std::ifstream source(SIMPLEGL_GLTF_FIXTURES "/images/checker.png", std::ios::binary);
    const std::vector<char> encoded(std::istreambuf_iterator<char>{source}, {});
    const auto bytes = std::as_bytes(std::span(encoded));
    MeshData quad;
    quad.vertices = {{{-1, 1, 0}}, {{1, 1, 0}}, {{-1, -1, 0}}, {{1, -1, 0}}};
    quad.indices = {0, 2, 1, 1, 2, 3};
    quad.texture_coordinates = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    quad.textures.push_back({.image = {bytes.begin(), bytes.end()},
        .min_filter = MeshFilter::nearest, .mag_filter = MeshFilter::nearest});
    quad.draw_ranges.push_back({.index_count = 6, .texture = 0, .alpha_cutoff = 0.75f});
    Mesh3D original;
    {
        const auto batch = scene.cache_textures();
        const auto first = scene.create_mesh(quad);
        const auto nested = scene.cache_textures();
        original = scene.create_mesh(quad);
        expect(batch.uploads() == 1 && nested.reused() == 1 && batch.bytes_saved() == 16,
               "nested batches share a single RGBA image");
        auto other = quad;
        other.textures.front().wrap_s = MeshWrap::clamp;
        const auto clamped = scene.create_mesh(other);
        other.textures.front().process_rgba = [](std::span<unsigned char> pixels) { pixels[0] = 0; };
        const auto processed = scene.create_mesh(other);
        expect(batch.uploads() == 3, "samplers and color transforms are distinct cache keys");
        other.textures.front().image.clear();
        expect_throw<std::invalid_argument>([&] { (void)scene.create_mesh(other); }, "empty texture in batch");
        expect(batch.uploads() == 3 && batch.reused() == 1, "failed uploads do not enter the texture cache");
    }
    {
        const auto next = scene.cache_textures();
        const auto again = scene.create_mesh(quad);
        expect(next.uploads() == 1 && next.reused() == 0, "ending a batch drops the encoded keys");
    }
    auto variant = quad;
    variant.textures.clear();
    const auto mesh = scene.create_mesh(variant, &original);
    expect_throw<std::invalid_argument>([&] { (void)scene.create_mesh(quad, &original); }, "ambiguous texture ownership");
    original = {}; // The variant must still sample all four texels.
    std::vector<Color> image(64 * 64);
    renderer.begin();
    scene.draw(mesh, {});
    renderer.read_pixels(image);
    color_is(pixel(image, 16, 16), red, "texture top-left");
    color_is(pixel(image, 48, 16), {0, 255, 0, 255}, "texture top-right");
    color_is(pixel(image, 16, 48), blue, "texture bottom-left");
    color_is(pixel(image, 48, 48), {0, 0, 0, 255}, "alpha cutout leaves the clear color");
    renderer.end();

    quad.normals.assign(4, Vec3{0,0,1});
    const auto belt = scene.create_mesh(quad);
    const PhongLighting flat{.ambient=1, .diffuse=0, .specular=0};
    renderer.begin();
    scene.draw_lit(belt, {}, {}, {0,0,1}, flat, {}, false, {}, {}, 0, {0,.5f});
    renderer.read_pixels(image);
    color_is(pixel(image, 16, 16), blue, "offset textured surface");
    color_is(pixel(image, 16, 48), red, "offset wraps with sampler");
    renderer.end();
    renderer.begin();
    scene.draw_lit(belt, {}, {}, {0,0,1}, flat);
    renderer.read_pixels(image);
    color_is(pixel(image, 16, 16), red, "offset resets on next draw");
    renderer.end();

    // Both UV components travel in the fourth lanes of normal columns.
    // Exercise distinct offsets within one batch, with non-uniform scaling.
    const Mat4 narrow = scaling({.5f,.75f,1});
    const std::array<LitInstance,2> strips{{
        {translation({-.5f,0,0}) * narrow, {}, {.5f,0}},
        {translation({ .5f,0,0}) * narrow, {}, {0,.5f}}
    }};
    renderer.begin();
    scene.draw_lit_instances(belt, strips, {}, {0,0,1}, flat);
    renderer.read_pixels(image);
    color_is(pixel(image,8,16), {0,255,0,255}, "horizontal UV phase in a batch");
    color_is(pixel(image,40,16), blue, "vertical UV phase in a batch");
    expect(renderer.stats().draw_calls==1, "independent offsets share a batch");
    renderer.end();

    // Lay the checker on the ground, then project a second texture in
    // world space. Changing the eye must not move the mask on the quad.
    const std::array<std::uint8_t,4> coverage{0,255,128,255};
    auto mask = renderer.create_mask_texture({2,2},coverage,Filter::nearest);
    const PlanarOverlay overlay{mask,{3,6,2,2},{255,255,255}};
    const auto model = translation({4,0,7}) * rotation_x(-1.5707963f);
    const auto vp = rotation_x(1.5707963f) * translation({-4,0,-7});
    for (auto eye : {Vec3{4,2,4}, Vec3{103,8,-32}}) {
        renderer.begin();
        scene.draw_lit(belt, model, vp, eye, flat, {}, false, {}, {}, 0, {}, &overlay);
        renderer.read_pixels(image);
        color_is(pixel(image,16,16), red, "clear overlay keeps the base sampler");
        color_is(pixel(image,48,16), {255,255,255}, "full world mask");
        color_is(pixel(image,16,48), {128,128,255}, "partial world mask");
        color_is(pixel(image,48,48), {0,0,0}, "overlay preserves cutouts");
        renderer.end();
    }
    auto limited = overlay;
    const auto check_bounds = [&](Rect area, std::size_t triangles) {
        limited.draw_bounds = area;
        renderer.begin();
        scene.draw_lit(belt, model, vp, {4,2,4}, flat, {}, false, {}, {}, 0, {}, &limited);
        expect(renderer.stats().triangles == triangles, "world XZ bounds on a transformed surface");
        renderer.end();
    };
    check_bounds({-1,-1,2,2}, 0);
    check_bounds({3,4,2,1}, 0);
    check_bounds({1,6,1,2}, 0);
    check_bounds({4,7.5f,1,1}, 2);
    limited.draw_bounds = Rect{};
    expect_throw<std::invalid_argument>([&] {
        scene.draw_lit(belt, model, vp, {}, flat, {}, false, {}, {}, 0, {}, &limited);
    }, "invalid overlay draw bounds");
    const PlanarOverlay invalid{mask,{},red};
    expect_throw<std::invalid_argument>([&] {
        scene.draw_lit(belt, model, vp, {}, flat, {}, false, {}, {}, 0, {}, &invalid);
    }, "invalid overlay area");

    // Two masks can share one texture. Only the selected alpha channel
    // becomes a weight, so the other channel can still reject cutouts.
    auto paint = quad;
    paint.textures.clear();
    for (auto& v : paint.vertices) v.color.a = 0;
    auto masked = scene.create_mesh(paint, &belt);
    const auto bytes_before = masked.gpu_bytes();
    masked.set_tint_mask(TintMask::vertex_alpha);
    renderer.begin();
    scene.draw_lit(masked, {}, {}, {0,0,1}, flat, blue);
    renderer.read_pixels(image);
    color_is(pixel(image,16,16), red, "zero vertex weight keeps the original red");
    color_is(pixel(image,48,48), {0,0,0}, "texture cutout still active with vertex tint mask");
    renderer.end();

    variant.normals = quad.normals;
    auto decal = scene.create_mesh(variant, &belt);
    decal.set_tint_mask(TintMask::texture_alpha);
    renderer.begin();
    scene.draw_lit(decal, {}, {}, {0,0,1}, flat, blue);
    renderer.read_pixels(image);
    color_is(pixel(image,48,48), {127,127,255}, "half alpha blends tint on opaque texture");
    color_is(pixel(image,16,16), {0,0,0}, "full texture mask weight");
    renderer.end();
    expect(masked.gpu_bytes()==bytes_before, "tint masks reuse existing attributes");

    quad.textures[0].process_rgba = [](std::span<unsigned char> pixels) {
        for (std::size_t i = 0; i < pixels.size(); i += 4)
            std::swap(pixels[i], pixels[i + 2]);
    };
    const auto swapped = scene.create_mesh(quad);
    renderer.begin();
    scene.draw(swapped, {});
    renderer.read_pixels(image);
    color_is(pixel(image, 16, 16), blue, "process decoded texture before upload");
    color_is(pixel(image, 48, 48), {0, 0, 0, 255}, "processed cutout keeps alpha");
    renderer.end();
}
}

int main() {
    static_assert(!std::is_copy_constructible_v<Mesh3D>);
    static_assert(std::is_nothrow_move_constructible_v<Mesh3D>);
    try {
        height_field();
        math_and_loader();
        phong_gouraud();
        lighting_changes();
        animated_triangle();
        lit_instances();
        glass_material();
        depth_and_pipeline();
        frustum_culling();
        textured_cutout();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
