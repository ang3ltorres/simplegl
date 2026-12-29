# simplegl

A small C++20 2D and 3D rendering library for **Linux, Android and WebAssembly**.
Linux uses GCC and Android uses the NDK. Both use SDL3 and EGL.
The browser build uses Emscripten and SDL3. All three run the same OpenGL ES 3.0 renderer and GLSL ES `#version 300 es` shaders
through native GLES or [WebGL 2](https://emscripten.org/docs/porting/multimedia_and_graphics/OpenGL-support.html).

The current API covers textured sprites, atlas regions, solid rectangles,
rotation, tinting, UV flips, an axis-aligned camera, scissor clipping,
alpha/opaque/additive blending, offscreen render textures, and a lightweight
`Sprite` class. PNG/JPEG/BMP/TGA files can be loaded directly. SDL events remain available directly.

The optional `simplegl::audio` target provides WAV, FLAC, Ogg Vorbis, and MP3 playback through
miniaudio, with decoded effects, streaming music, mixing, looping, and volume controls.
The optional `simplegl::text` target renders TrueType fonts with FreeType and
single-channel glyph atlases.
The optional `simplegl::three_d` target adds colored triangle meshes, Phong
lighting with Gouraud shading, depth testing, camera matrices, and glTF 2.0
loading with fastgltf.
The core's optional physics support provides a Jolt-based capsule controller,
static mesh collision, and a moving lift through `<simplegl/physics.hpp>`.
Kinematic boxes accept full rigid transforms for tilting platforms.
An idle capsule that exactly repeats a step on static terrain can reuse
its contacts until motion, a jump, a change of shape, or a nearby body
requires another solve. It stays in collision queries while resting.
`Character::blocking_box(direction)` returns the handle of the kinematic
box that most directly blocked the capsule in the last contact update.
It reads existing contacts, including compound shapes and barriers hidden
from rays. It returns an empty optional when no box opposed that direction.
Debris exposes the last simulated center of each part and accepts additive
linear and angular velocity, including after the body has gone to sleep.
World stepping is synchronous. On Linux, in scenes with debris and at least 192 active
rigid bodies, Jolt can share the solve with up to three extra workers.
The world creates them on demand and reuses them across bursts. Character
movement stays in registration order and small steps run on the caller.
`SpringBody` simulates a box suspended at its local origin on six damped axes.
Apply an impulse at the contact point, advance the world, and multiply the
interpolated result into the parent transform. These local bodies are isolated
from contacts and ray tests. Their mass, dimensions and the offset of the
impulse determine translation and rotation. Release them after `active()`
becomes false if the effect occurs infrequently.

Textures also accept decoded RGBA8 buffers, so applications can supply other
image formats through their own
decoders. CMake retrieves missing
third-party source dependencies and compiles them as part of the normal build.

## Build and run on Linux

Requirements: GCC with C++20 support (GCC 12 or newer recommended), CMake 3.24+,
GNU Make, pkg-config, and your OS's window-system/EGL/GLES development files.
On distributions providing these packages:

```sh
sudo apt install g++ cmake make fonts-dejavu-core pkg-config libegl-dev libgles-dev libx11-dev libxext-dev
```

SDL3, miniaudio, and FreeType do not require manual downloads or installation. An installed
compatible SDL3 is reused automatically. Otherwise CMake fetches and builds SDL3.
For native Wayland builds, also provide the distribution's Wayland development
packages, including its scanner/protocols and xkbcommon.

```sh
cmake -S . -B build/release -G "Unix Makefiles" \
    -DCMAKE_C_COMPILER=gcc \
    -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_BUILD_TYPE=Release \
    -DSIMPLEGL_OPTIMIZE_SIZE=ON \
    -DSIMPLEGL_ENABLE_IPO=ON
cmake --build build/release --parallel
./build/release/simplegl_demo
```

The demo needs no external assets. Escape closes it. For a short smoke run:

```sh
./build/release/simplegl_demo --hidden --frames 3
```

## Android

On Linux, install a side-by-side Android NDK with the Android SDK tools. The
[NDK CMake toolchain](https://developer.android.com/ndk/guides/cmake) selects
its own compiler. The host build still uses GCC. The wrapper searches
`ANDROID_HOME`, `ANDROID_SDK_ROOT` and then `~/Android/Sdk`. Use
`-DSIMPLEGL_ANDROID_NDK=/absolute/path/to/ndk` to pin a version.

```sh
cmake -S . -B build -G "Unix Makefiles"
cmake --build build --target android
```

This builds libraries for arm64-v8a and x86_64 with API 26 as the minimum.
Each ABI has its own `build/android/<abi>` directory. Set
`-DANDROID_ABIS=arm64-v8a` for a single architecture. The Android build
uses shared SDL3, native GLES 3, AAudio/OpenSL ES and ENet. To ship an app,
use [SDLActivity](https://wiki.libsdl.org/SDL3/README-android), include
`<SDL3/SDL_main.h>` in the entry point, and link the game as `libmain.so`.
Package it with `libSDL3.so` and the matching SDL Java sources. The game
owns its manifest, assets, signing key and Android permission prompts.

## WebAssembly

Install and activate the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html)
once. The `wasm` target searches `PATH`, `EMSDK` and `~/.local/opt/emsdk`.
A different installation can be selected with `-DEMCMAKE=/path/to/emcmake`.
Linux builds work without the SDK.

```sh
cmake -S . -B build -G "Unix Makefiles"
cmake --build build --target wasm
ctest --test-dir build/wasm --output-on-failure
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/wasm
```

Open [the demo](http://127.0.0.1:8000/simplegl_demo.html) in a WebGL 2 browser.
The target uses a separate `build/wasm` tree, including its own static SDL3
and dependency archives. It inherits the module switches. The default is
Release with six compile jobs. Configure `WASM_BUILD_TYPE` and `WASM_BUILD_JOBS`
in the outer build to change those defaults. The SDK currently warns about
shared libraries with CMake 4.2.3. This build uses static libraries.

For an independent web-only build, use the SDK directly.

```sh
emcmake cmake -S . -B build-web -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --parallel 6
```

A parent project that uses
`add_subdirectory` can call `simplegl_add_wasm_target()` once in its native
configuration to create its own `wasm` target. Pass any required cache settings
as arguments. Install web and Linux packages into separate prefixes.

### One application loop

```cpp
#include <simplegl/application.hpp>
#include <simplegl/simplegl.hpp>

struct Game final : simplegl::Application {
    simplegl::Renderer renderer;

    simplegl::NextFrame frame() override {
        SDL_Event event;
        while (renderer.poll_event(event)) {
            if (event.type == SDL_EVENT_QUIT) return simplegl::NextFrame::quit;
        }
        renderer.begin({22, 37, 48});
        renderer.fill_rect({12, 12, 40, 40}, {120, 235, 140});
        renderer.end();
        return simplegl::NextFrame::on_event;
    }
};

int main() {
    simplegl::run(std::make_unique<Game>());
}
```

Keep persistent state in the application object. `run` owns it until quit.
Linux and Android wait for SDL input when idle. On Android the loop disables
SDL's poll sentinel during that wait so idle screens can sleep. Normal frames
keep SDL's protection against input starvation. The browser
schedules a callback with `requestAnimationFrame` and returns from `run`.
Use `animate` for moving scenes, `on_event` for a static screen that needs
only SDL input, and `poll` for asynchronous work such as a network lobby.
Return promptly from a frame so the browser can dispatch input and complete I/O.
The browser can render into a full-window `<canvas id="canvas">` sized with CSS.
Jolt uses one serial job queue on the web. No shared memory or cross-origin
isolation headers are required. Physics builds use WebAssembly SIMD.

For lockstep movement, the physics component also supplies
`<simplegl/simulation_math.hpp>`. `simplegl::sim` exposes Jolt trigonometry
for bounded angles in radians and a length helper. Use `-ffp-contract=off`
in gameplay code and define portable random sampling and explicit update order.
Cross-platform deterministic math alone cannot synchronize game state.

### Networking

`simplegl::network` exposes the same `NetworkHost` API on all targets.
Linux and Android connect directly over IPv4 with ENet. A browser uses a
[WebSocket](https://emscripten.org/docs/porting/networking.html) relay on the
page's origin. Use the same nonzero port number as the room ID on each end
and an empty address on the browser client. All web packets are reliable
and ordered. Native and browser peers use separate sessions.

For browser rooms, use `python3 tools/serve_web.py /path/to/web-output`
with Python 3.10+ and `websockets` 15. The output directory should contain only
files intended for the players. Set `--bind` to the server's LAN address for
other machines on a trusted network. The default is loopback on port 8000.
Room numbers are public and the development relay has no authentication.
The game host handles seats and commands. The relay forwards binary messages.

## Dependency retrieval and reuse

Third-party source retrieval uses CMake `FetchContent`, pinned revisions,
SHA-256 checks, and TLS verification.

| Dependency | Version | Behavior |
| --- | --- | --- |
| SDL3 | 3.4.2 source fallback; compatible installed 3.2+ accepted | Reuse the requested installed static/shared target, otherwise fetch and compile |
| miniaudio | 0.11.26 | Fetch when audio is enabled, compile its implementation once into `simplegl_audio` |
| stb_vorbis | Bundled with pinned miniaudio | Compiled into the same audio implementation; no separate codec download |
| FreeType | 2.14.3 | Fetch when text is enabled; compile only the TrueType/SFNT/grayscale subset into `simplegl_text` |
| stb_image | 2.34, commit `6b5799bae8a1fe3792691ef4b72ae26434c3e799` | Fetch through CMake; compile PNG/JPEG/BMP/TGA decoding into a separate core archive object, linked only if file loading is used |
| fastgltf | 1.0.2 | CMake fetches and builds the static glTF parser with its pinned simdjson and simdutf dependencies when 3D is enabled |
| LZ4 | 1.10.0 | Enable `SIMPLEGL_BUILD_COMPRESSION` to link `simplegl::compression` for bounded LZ4 blocks. Disabled by default. |
| ENet | 1.3.18 | CMake builds the native transport when networking is enabled. The browser uses the SDK WebSocket API. |
| Jolt Physics | 5.7.0 | CMake fetches and builds the static CPU library when `SIMPLEGL_BUILD_PHYSICS` is enabled |

Sources stay under `build/release/_deps`. Subsequent configure/build steps reuse
the downloaded sources and unchanged object files; they do not download or rebuild
everything. Deleting the build directory also deletes that build's dependency cache.
For Linux, provide the compiler, graphics drivers and development SDK on the host.

Use `-DSIMPLEGL_USE_SYSTEM_SDL=OFF` to require CMake's pinned SDL source build,
and `-DSIMPLEGL_STATIC_SDL=ON` to select static SDL. If the requested installed
variant is missing, CMake builds that variant. SDL's own tests/examples are disabled.
Fetched SDL's headers, library, package config, and license are included on install.
The installed simplegl package also retains the SDL source fallback for consumers.

For a 2D rendering-only build, set `-DSIMPLEGL_BUILD_AUDIO=OFF -DSIMPLEGL_BUILD_TEXT=OFF
-DSIMPLEGL_BUILD_3D=OFF -DSIMPLEGL_BUILD_PHYSICS=OFF`. The Pong target requires
text. CMake's standard
`FETCHCONTENT_SOURCE_DIR_SIMPLEGL_SDL3` and
`FETCHCONTENT_SOURCE_DIR_SIMPLEGL_MINIAUDIO` / `FETCHCONTENT_SOURCE_DIR_SIMPLEGL_FREETYPE` /
`FETCHCONTENT_SOURCE_DIR_SIMPLEGL_FASTGLTF` /
`FETCHCONTENT_SOURCE_DIR_JOLT_PHYSICS` and `FETCHCONTENT_SOURCE_DIR_SIMPLEGL_STB`
overrides can point to existing
source checkouts for offline use. Network access is needed only when required
source archives are not already available in the build cache or supplied locally.

### Pong example

Build and run the separate game target (with examples and text enabled):

```sh
cmake --build build/release --target simplegl_pong
./build/release/simplegl_pong
```

Play against the CPU using **W/S** or **Up/Down**. **Space** serves or pauses,
**R** resets the match, **Tab** switches between CPU and two-player mode, and
**Escape** quits. In two-player mode, the left paddle uses W/S and the right
paddle uses Up/Down. First to seven wins; Space starts another match. Losing
window focus pauses play.

When audio is enabled, Pong preloads short procedural paddle, wall, and point
effects using `simplegl::audio`. No files are loaded during collisions. Use
`--mute` to disable sound; hidden/finite smoke runs are automatically silent.
The game continues without audio if no playback device is available.

Pong uses a 120 Hz fixed physics timestep and a speed-limited AI. CMake looks
for the bundled `tests/assets/COMIC.TTF` first, then a system DejaVu Sans or
Liberation Sans. You can pass `-DSIMPLEGL_PONG_FONT=/path/to/font.ttf`
at configure time. Use a proportional face with printable ASCII and é.
Pong and the 3D demo load the chosen file from `assets/COMIC.TTF` beside
their executables. Pong also accepts `--font FILE.ttf` at runtime.

Pong pre-bakes only its required characters at four sizes, groups text by atlas,
and uses five draw calls per normal frame: one opaque geometry batch and four
alpha-blended text batches. Its staging buffer holds 1024 instances (44 KiB).
For a deterministic rendering smoke run or a single-frame BMP capture:

```sh
./build/release/simplegl_pong --hidden --frames 600
./build/release/simplegl_pong --hidden --screenshot build/pong.bmp
ctest --test-dir build/release -R simplegl.pong --output-on-failure
```

### 3D scene

```sh
cmake --build build/release --target simplegl_scene3d
./build/release/simplegl_scene3d
```

Color Garden loads its checkerboard, cube, and pyramid from local GLB files.
Phong lighting gives the colored meshes glossy highlights. Gouraud shading
interpolates the lighting across each triangle for a retro plastic look.
One cube buffer is reused for the boxes and pillars. Pass `--unlit` to display
the original flat colors.
The text overlay shows the controls over the depth-tested scene. Building
the 3D demo requires FreeType even with `SIMPLEGL_BUILD_TEXT=OFF`.

**Arrow keys** orbit the camera, **mouse wheel** zooms, **Space** pauses object
animation, **R** resets the view, and **Escape** quits. To view your own glTF model or run
a deterministic smoke test/capture:

```sh
./build/release/simplegl_scene3d --gltf /path/to/model.glb
./build/release/simplegl_scene3d --hidden --frames 120
./build/release/simplegl_scene3d --hidden --screenshot build/scene3d.bmp
```

The custom model is centered, scaled to fit, and placed on the floor. Keep any external glTF geometry buffers at the paths referenced by the file.
The optional `simplegl.sarge` test runs the viewer for 30 frames using the
bundled [glTF fixture](tests/assets/README.md).
CMake copies bundled scene assets next to the executable, so its working directory
does not matter. Set `SIMPLEGL_BUILD_3D=OFF` to omit the renderer, parser, and scene.

## Use in your application

With this directory included as a subproject:

```cmake
set(SIMPLEGL_BUILD_EXAMPLES OFF CACHE BOOL "")
set(SIMPLEGL_BUILD_TESTS OFF CACHE BOOL "")
add_subdirectory(path/to/simplegl)
target_link_libraries(my_game PRIVATE simplegl::simplegl)
```

Or install and consume the CMake package:

```sh
cmake --install build/release --prefix "$PWD/install"
```

```cmake
find_package(simplegl 0.1 CONFIG REQUIRED)
target_link_libraries(my_game PRIVATE simplegl::simplegl)
```

Pass `-DCMAKE_PREFIX_PATH=/path/to/simplegl/install` to your game's configure step.
The exported target supplies C++20 and its link dependencies.

Link `simplegl::audio` for audio, `simplegl::text` for fonts, and `simplegl::three_d`
for 3D/glTF. Core-only executables do not pull their implementations into the binary.

Physics uses `simplegl::simplegl`. Include `<simplegl/physics.hpp>` for
`simplegl::TrainingCourse`, `simplegl::PhysicsPose`, and `simplegl::PhysicsWorld`.
With a `simplegl::MeshData` map from `<simplegl/mesh3d.hpp>`, create the world
and advance it at `PhysicsWorld::ticks_per_second` (60 Hz).

```cpp
simplegl::TrainingCourse course(map.bounds.min.y);
simplegl::PhysicsWorld world(map, course, {0, map.bounds.min.y, 0});
world.step({0, 0, 4});  // Walking velocity in world units per second.
const simplegl::PhysicsPose pose = world.pose(1.0f);
```

Pass `true` as the second argument to `step` on the tick you want to request a jump.

For multiple characters, create one world and queue each character's movement
before advancing the shared simulation once per tick.

```cpp
simplegl::PhysicsWorld world(map);
simplegl::Character player(world, {0, 0, 0});
simplegl::Character guard(world, {4, 0, 0});

// Inside the fixed update loop
player.move({0, 0, 4});
guard.move({-1, 0, 0});
world.step();
const auto position = player.feet();
```

Pass a `CharacterCapsule` as the third constructor argument to choose the total
height and radius. Both must be finite and positive, with height greater than
the diameter. Use `try_set_capsule({.height = 1.2f, .radius = 0.25f})` to
resize at the feet. If clearance is blocked it returns false and `capsule()`
still reports the previous dimensions.

The capsules collide with each other and ride moving platforms. Use
`feet(interpolation)` for rendering between ticks. A character driven by
`set_external_position()` participates in collisions at its supplied position.
An optional second argument supplies authoritative capsule dimensions without
a local clearance check. Calling `move()` or `respawn()` resumes local simulation.

With physics or 3D enabled, the core also includes matrix transforms and
a regular height field in `<simplegl/height_field.hpp>`. Samples are relative to
the origin, in rows of increasing Z with X varying fastest. The collision
mesh, interpolation and ray intersections share a diagonal from the lower
grid index to the opposite corner of each cell.

```cpp
simplegl::HeightField ground({-5, 0, -5}, 2, 2, 10, {0, 0, 0, 1});
simplegl::PhysicsWorld world(ground.mesh());
const float y = ground.height(0, 0);
auto hit = ground.cast_ray({0, 5, 0}, {0, -10, 0});
```

`height` clamps outside the grid. `cast_ray` returns an optional fraction of
the supplied displacement and stops at the grid edge. Use `world.cast_ray`
when other physics bodies should participate. Box handles remain unique
within a world after removal. The reverse lookup checks the live Jolt ID,
so old exclusion lists cannot hide a replacement object. Set poses directly
for teleports. Use `move_kinematic_box` with a rigid matrix each fixed tick
when a character should inherit the motion.

For an obstacle made of several boxes, pass a span of `ColliderBox` values
to `world.set_kinematic_boxes(handle, parts)` between ticks. Each part uses
a rigid local pose and positive half extents. The object keeps one stable
handle for ray hits, exclusions, motion and removal as its shape changes.

To checkpoint a scene between steps, capture each character and spring with
`.capture()` and apply `.restore(motion)` to its replacement. Rebuild the static
scene first. Kinematic boxes can be recreated in any order. Pass a table from
new index to saved handle plus the original `kinematic_count()` to
`restore_kinematic_handles` before restoring characters. This preserves gaps
and ray exclusions. `Debris::capture` fills a span of `DebrisPart` descriptions
for a fresh debris effect with the current poses, joint frames, velocities
and sleeping state. The next step uses the saved character support and
platform velocity. Jolt rebuilds contact caches and solver impulses.

For selective passage, assign a bit mask with `character.set_collision_groups(mask)`.
The optional fourth argument to `add_kinematic_box` lists the groups allowed
through the obstacle. Any shared bit grants access. Both masks default to zero.
The third argument still controls ray visibility independently.

Use `find_package(simplegl CONFIG REQUIRED COMPONENTS physics)` to require
physics in an installed package. CMake links the bundled Jolt archive through
the core target. Static linking brings it into executables that use physics.

```cpp
#include <simplegl/simplegl.hpp>

int main() {
    simplegl::Renderer renderer({.title = "My game", .size = {800, 600}});
    bool running = true;
    while (running) {
        SDL_Event event;
        while (renderer.poll_event(event)) {
            if (event.type == SDL_EVENT_QUIT ||
                event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                running = false;
            }
        }
        if (!running) break;

        renderer.begin({15, 20, 30, 255});
        renderer.fill_rect({100, 100, 64, 64}, {70, 180, 230, 255});
        renderer.end();
    }
}
```

For textures, pass a contiguous `std::span<const simplegl::Color>` containing
exactly `width * height` RGBA8 pixels in top-to-bottom order:

```cpp
auto texture = renderer.create_texture({width, height}, pixels);

renderer.begin();
renderer.draw(texture, {20, 20, 64, 64});
renderer.draw_region(texture, {0, 0, 16, 16}, {100, 20, 64, 64},
                     {.rotation = 0.3f, .origin = {0.5f, 0.5f}});
renderer.end();
```

Texture filtering defaults to nearest. Linear filtering is available. Atlas
regions should have extruded edge pixels/padding if using linear filtering,
because filtering can sample neighboring atlas texels. Textures use
clamp-to-edge addressing and have no mipmaps.

## glTF meshes and 3D rendering

```cmake
target_link_libraries(my_game PRIVATE simplegl::three_d)
```

```cpp
#include <simplegl/mesh3d.hpp>

simplegl::Renderer renderer({.depth_buffer = true});
simplegl::Renderer3D scene(renderer);
auto mesh = scene.create_mesh(simplegl::load_gltf("assets/model.glb"));

renderer.begin();
const auto size = renderer.framebuffer_size();
const auto camera = simplegl::perspective(0.85f,
    static_cast<float>(size.width) / static_cast<float>(size.height), 0.1f, 80.0f) *
    simplegl::look_at({4, 3, 6}, {0, 0, 0});
scene.draw(mesh, camera * simplegl::rotation_y(0.4f));
renderer.end();
```

For a static scene with named groups, shared meshes or placement markers,
include `<simplegl/gltf_scene.hpp>` and call `load_gltf_scene`. It parses
the selected scene once. Traverse `roots` and each node's `children` in
authored order. Each `transform` already includes its parents. A node's
optional `mesh` indexes `meshes`, where each entry has a name and local
`MeshData`. Upload each entry once, then draw its instances using the
corresponding node transforms. Empty nodes carry transforms with no draw
cost. Use `load_gltf` for a baked skin or `load_animated_gltf` for clips.

When several models use the same image, hold `auto batch = scene.cache_textures();`
around their `create_mesh` calls. A matching encoded image, sampler and RGBA
transform share one upload. Use deterministic transforms in this scope. The
last batch handle releases the comparison data and each mesh keeps its GPU
images alive. Use `batch.uploads()`, `batch.reused()` and `batch.bytes_saved()`
to measure reuse. The byte count covers RGBA base levels before mipmaps.
Batches are local to one `Renderer3D`.

3D depth storage is opt-in through `WindowOptions::depth_buffer` or
`RenderTextureOptions::depth_buffer`. Ordinary 2D windows and render textures
remain depth-free. `Renderer3D` can be constructed on a depth-free window for
offscreen use; each mesh draw checks the active target for depth storage. With
depth enabled, `begin` and `clear` clear both color and depth. Mesh draws use the
full active target and their supplied transform;
the 2D view/scissor applies only to 2D draws. Buffered 2D commands are flushed
before a mesh, and the core restores the 2D pipeline when drawing sprites/text
after a mesh. Call order is preserved; 2D overlays bypass depth testing.

`load_gltf` loads the default glTF 2.0 scene, or the first scene when the file
does not designate a default. It accepts `.gltf` and `.glb` with embedded geometry
or local external buffers. The importer preserves indexed triangles and
converts triangle strips and fans to triangle lists. It bakes node transforms
and the default pose of skins with up to four joint influences per vertex.
The importer sizes the geometry buffers from the selected scene's triangle
primitives. Material base-color factors multiply `COLOR_0` when present.
With `load_textures`, opaque and alpha-cutout primitives are grouped by
texture and cutoff. glTF `BLEND` primitives follow them in authored order.
They test depth and composite with straight alpha, leaving depth unchanged.
Procedural meshes can set `MeshDrawRange::alpha_blend` for the same behavior.
Place glass after the contents it covers. Overlapping transparent surfaces
still require back-to-front submission. Lines and points are skipped.

GPU positions and colors occupy 16 bytes per vertex. Lit meshes store four
additional bytes per vertex for packed normals.
Indices use 16 bits when possible and 32 bits otherwise. `create_mesh` uploads
immutable buffers once and retains no CPU vertex/index copy; callers may release
`MeshData` after upload. `Mesh3D::gpu_bytes()` reports logical vertex/index bytes,
excluding driver metadata and depth/window buffers. Reuse a mesh with different
transforms/tints instead of uploading duplicate geometry.

`Mat4` is column-major, uses column vectors, and represents a right-handed world
with Y up. Angles are radians; GLES clip depth is `[-1, 1]`. Matrix helpers validate
frustums/cameras and use no heap allocation. Back-face culling is optional and
assumes counterclockwise winding. The renderer computes a bounding box for each
material range at upload. Both lit and unlit draws skip ranges entirely outside
the camera frustum. Frame statistics count the calls and triangles sent to GLES.

For selective color changes, call `mesh.set_tint_mask(TintMask::vertex_alpha)`
or use `TintMask::texture_alpha` for decals within a single triangle. A value
of zero keeps the authored color, 255 uses the full draw tint and intermediate
values blend the two. The selected channel stops affecting cutouts in
`draw_lit`. The other alpha channel still works for cutouts. The default
`TintMask::none` applies the tint everywhere. The setting belongs to one
mesh, including when other meshes share its textures. Unlit draws are unchanged.

For lit drawing, opt in to normals when loading glTF or supply one normal per
vertex in a procedural `MeshData`. The importer transforms authored normals
alongside geometry, including the default skin pose, and generates flat face
normals for primitives without them. The renderer uploads packed normals once.
It computes ambient, diffuse, and specular light in the vertex shader and
interpolates the resulting RGB across faces. `PhongLighting` exposes one
directional light, strengths in `[0, 1]`, and a positive shininess exponent.
The light direction and eye position are in world space.

```cpp
auto lit_mesh = scene.create_mesh(
    simplegl::load_gltf("assets/model.glb", {.load_normals = true}));
const simplegl::Vec3 eye{4, 3, 6};
const auto view_projection = simplegl::perspective(0.85f, 1.5f, 0.1f, 80.0f)
    * simplegl::look_at(eye, {0, 0, 0});
renderer.begin();
scene.draw_lit(lit_mesh, simplegl::rotation_y(0.4f), view_projection, eye);
renderer.end();
```

Use `auto model = load_animated_gltf(path, true)` to read a skinned model
without creating a renderer. For example, set `process_rgba` on each of
`model.mesh.textures` before calling `scene.create_mesh(model.mesh)`.
The joint names and precomputed clips stay in `model.joints` and `model.clips`.
For attaching geometry across compatible rigs, `model.inverse_bind[i]` maps mesh
coordinates into joint `i`'s local bind space. Missing inverse bind matrices
default to identity. The loader reads this palette once for all clips.
If the file also contains separate static parts, pass the name of the
scene root that holds the entire skin and skeleton as the third argument.

Use `load_animated_gltf(scene, path, &bind_mesh, true)` for a textured
character with a CPU copy of the bind pose. When deriving a second mesh
from that geometry, leave its `textures` array empty and keep the material
indices and UVs. `scene.create_mesh(part, &character.mesh)` shares the
uploaded texture set in the same context. Either mesh can be released first.

For a pose that stays fixed, call `bake_pose(part, palette)` before uploading
the CPU geometry. It updates positions, normals and bounds, keeps material
ranges and UVs and releases the weights. Instances can then share that pose
using ordinary model transforms without sending joint matrices every frame.

Allocate a palette of `clip.joint_count` matrices once per independent pose.
Use `clip.sample(seconds, palette)` to loop or `clip.sample_clamped(seconds, palette)`
to play a motion once. The latter holds the first pose before time zero and the
last pose from `clip.duration` onward. Both use the same precomputed frames.

Use `draw_lit_instances` for many opaque copies of one mesh. Pass a span of
`LitInstance` transforms, tints, UV offsets and optional `dissolve` values.
Each copy can use a different screen-door coverage from 0 (solid) to 1
(hidden) without increasing its uniform footprint. For animated meshes append
one equally sized joint palette per copy, in the same order. The renderer
culls whole copies, packs visible poses into a bounded stream and submits
one instanced draw per material run. The first draw compiles the relevant
GLES variant. Keep order-sensitive coplanar surfaces and blended transparent
effects in their own passes. The renderer sizes lit batches using the
context's vertex uniform limit. It reserves space for lighting and shares
up to 32 KiB of scratch memory across skinned and rigid batches.

For a stream of tracers or sorted billboards, `draw_instances` takes
`UnlitInstance` matrices and colors with a shared blend mode. Single-range
meshes use instanced draws. Multi-range meshes fall back to drawing each copy
in order so layers with different materials still composite correctly.

Skin storage follows the weights in the mesh. Rigid joints use the spare
byte in each packed normal. Two-weight meshes use 12 bytes per vertex for
joint data and larger blends use 20. The GPU keeps full float weights in
both blended layouts.

The optional `texture_offset` in `draw_lit` scrolls normalized UVs without a
vertex upload. The final optional `PlanarOverlay` projects a mask texture
onto world XZ. Give it a `mask8` texture, a world rectangle and an RGBA
color. Mask alpha times color alpha controls the blend after lighting and
distance fog. The first row maps to the minimum Z, and the edge texels
extend outside the rectangle. This works with cutouts and animated poses.
Draws without an overlay retain their original shaders.

For large rigid meshes, `PlanarOverlay::draw_bounds` optionally gives the
world XZ rectangle that still needs drawing. A draw range entirely outside
the rectangle can skip submission. Use this only if removing its depth is
safe. For example, include hills between the camera and a visible surface.
The rectangle is a culling hint. The mask still controls the color of any
range that crosses the boundary. Skinned meshes ignore the hint.

The unlit `draw` overload accepts
`Blend::alpha` or `Blend::additive` after the culling flag. Render opaque
geometry first, then translucent faces back to front. These passes keep
depth testing and leave the depth buffer unchanged. This allows a smoke
billboard to overlap a flash and still disappear behind a solid wall.

`Mesh3D` is move-only and retains its graphics context. It can outlive the window
wrapper; all GPU creation, drawing, and destruction use the main thread. Meshes
cannot be used with a different context. Scene rendering uses an existing
`Renderer::begin/end` frame. `FrameStats::draw_calls` includes meshes and sprites,
`triangles` counts submitted mesh triangles, and `rendered`/`uploaded_bytes` remain
the 2D quad/stream counters. Static mesh uploads happen outside normal rendering.

```sh
ctest --test-dir build/release -R simplegl.mesh3d --output-on-failure
```

## TrueType fonts

Include `<simplegl/font.hpp>` and link `simplegl::text`. This target includes the
core renderer automatically, and its static archive contains the FreeType subset;
installed consumers do not need to install or retrieve FreeType separately.

```cmake
target_link_libraries(my_game PRIVATE simplegl::text)
```

```cpp
simplegl::Font font(renderer, "assets/COMIC.TTF", {.pixel_size = 28});
const auto metrics = font.measure("Hello world");

renderer.begin();
renderer.set_blend(simplegl::Blend::alpha);
font.draw(renderer, "Hello world", {24, 24}, {230, 240, 255, 255});
renderer.end();
```

Fonts bake once at a fixed size. Measurement/drawing use cached glyphs, metrics,
and nonzero legacy kerning pairs, with no FreeType calls, C++ heap allocations,
or glyph uploads during drawing. FreeType's library/face and the CPU raster buffer
are released at the end of construction. Each visible glyph uses one ordinary
44-byte sprite instance. Adjacent glyphs from the same atlas share a batch.

Atlases use GLES 3.0 `R8` storage at **one GPU byte per texel**. The shared
fragment shader reads red-channel coverage as alpha. This saves 75% of texel storage compared with RGBA8.
Transparent padding prevents filtering adjacent glyphs. The atlas keeps only
used rows, within the configured width/height limit. The core renderer also exposes
`create_mask_texture` and `Texture::update_mask` for other coverage-mask uses;
RGBA and mask updates reject mismatched texture formats.

`FontOptions` defaults to printable ASCII. Set `characters` to an explicit UTF-32
glyph set for other characters or a smaller atlas. Space and `?` are always baked.
Up to 1024 unique glyphs are supported per font; glyphs not present in the font
or cache use the fallback. UTF-8 input, line breaks, four-space tabs, and invalid
UTF-8 replacement are supported. Layout is left-to-right with legacy kerning;
complex-script shaping, bidirectional layout, and OpenType GPOS shaping are not
provided. Other font drivers, color/bitmap font support, SVG, and optional
compression/image dependencies are disabled in the private FreeType build.

Draw position is the first line's top-left, not the baseline. `TextMetrics::size`
contains maximum line advance and total line height; `ink_bounds` reports the
actual glyph rectangles, including bearings, relative to that origin. Text uses
the current camera and clip. Select alpha blending for coverage; font drawing
preserves renderer state. Raster size is in world units, so camera/window scaling
also scales text. Bake another font size when sharper text at another scale is needed.

Fonts are move-only and tied to the renderer that created their atlas. They retain
the texture's graphics context and may outlive the renderer wrapper. Construction,
drawing, and destruction follow the renderer's main-thread rule. Loading errors,
unsupported faces, invalid parameters, and an overflowing atlas fail explicitly.

```sh
ctest --test-dir build/release -R simplegl.font --output-on-failure
```

## WAV, FLAC, Ogg Vorbis, and MP3 audio

Include `<simplegl/audio.hpp>` and link the separate `simplegl::audio` target:

```cmake
target_link_libraries(my_game PRIVATE simplegl::simplegl simplegl::audio)
```

```cpp
simplegl::AudioEngine audio;
auto effect = audio.load_sound("bounce.wav");
auto music = audio.load_sound("music.ogg", {.streaming = true, .looping = true});
music.set_volume(0.4f);
music.play();

// Later, from your game/control thread:
effect.play();
music.pause();
music.play();                 // Resume from the current cursor.
music.seek_seconds(12.0f);
music.stop();                 // Pause and rewind.
```

Keep `Sound` objects alive for the duration of playback. They are move-only and
retain their mixer/device, so they can outlive the `AudioEngine` wrapper. An empty
or moved-from sound rejects operations safely. Use one application thread for
control calls; miniaudio handles its playback and decode threads internally.
The wrapper exposes no spatial/3D audio API.

Files load synchronously. By default, effects are decoded to float PCM once,
avoiding compressed decoding on the playback thread. The mixer shares decoded
file data between voices loaded with the same path. Load a separate `Sound` for
each overlapping voice; call `stop()` then `play()` to retrigger a playing effect.
Loading and resource destruction belong outside time-critical gameplay paths.

Streaming uses two buffered pages. Linux decodes on a background worker. The
Web Audio backend processes jobs from its callback. After a streamed seek
or rewind, the audio graph may take a block to update the cursor and output. Vorbis callback-mode seeking can decode forward from an earlier
position and is best kept out of latency-sensitive paths. The wrapper caches
duration at load time, including an Ogg metadata probe when necessary.

Ogg files use the Vorbis codec. WAV, FLAC, and MP3 use miniaudio's built-in decoders.
ALSA and PulseAudio playback backends use runtime linking and require a working
Linux audio service or device for playback. Browser playback can require a click
or key press to resume the Web Audio context.

`AudioEngine::create_sound` copies normalized mono/stereo float PCM once and
supports source-rate conversion. Volume values are linear gains in `[0, 1]`;
several loud voices can still sum above full scale. The engine defaults to stereo
48 kHz. A decoded float buffer takes approximately `frames * channels * 4` bytes,
in addition to engine/voice metadata. Streaming memory depends on the buffered
window and decoder, rather than total track length.

For a device-free test/mixer, construct `AudioEngine({.device = false})` and call
`render` with interleaved float output. Offline mixing processes decode jobs
between small blocks without a worker thread. It cannot run concurrently with
other calls on the same engine, and `render` is rejected on a device-backed engine.

The player example can verify your own files:

```sh
./build/release/simplegl_audio_player effect.wav
./build/release/simplegl_audio_player music.ogg --stream --loop
./build/release/simplegl_audio_player music.mp3 --stream
./build/release/simplegl_audio_player tests/assets/tone.ogg --stream --muted --milliseconds 250
ctest --test-dir build/release -R simplegl.audio --output-on-failure
```

The audio tests need no sound device and check actual decoded samples for all
three formats in both load modes, plus seek, looping, EOF/replay, volume, mixing, PCM copying,
resampling, resource lifetimes, and invalid inputs. Test fixtures are locally
generated tones; no downloaded audio or FFmpeg build dependency is required.

## Core sprites and image loading

`Sprite`, `Texture`, and `RenderTexture` are available from
`<simplegl/simplegl.hpp>` and `simplegl::simplegl`, with no optional module needed.

```cpp
simplegl::Renderer renderer;
auto texture = renderer.load_texture("assets/hero.png");
// Alternatively: renderer.create_texture({width, height}, rgba_pixels).
simplegl::Sprite hero(texture);
hero.position = {120, 80};
hero.scale = {2, 1.5f};
hero.rotation = 0.25f; // Clockwise radians.
hero.origin = {0.5f, 0.5f}; // Normalized pivot; position is unrotated top-left.
hero.tint = {255, 180, 120, 200};
hero.flip_x = true;
// hero.set_region(simplegl::Rect{0, 0, 32, 32}); // Optional atlas region.
renderer.begin();
renderer.draw(hero);
renderer.end();
```

Sprites are copyable values with no heap allocation or GPU buffer of their own.
They reference textures without owning them: keep the `Texture` alive and at the
same address while a sprite uses it. Copying a sprite shares the image but gives
it independent transforms/tint. Negative scale components mirror their axes;
zero scale is culled. `set_texture(image)` resets the atlas region, while
`set_texture(image, false)` preserves a region if it fits the new image.
`set_region(std::nullopt)` returns to the full texture. Temporary textures cannot
be attached directly. Moving an ordinary `Texture` requires reattaching sprites
to its new object; moving a `RenderTexture` preserves its contained texture address.

`load_texture` decodes PNG, JPEG, BMP, or TGA to RGBA8, uploads it once, then frees
the decoded CPU pixels. Missing/corrupt files throw with an error message. The
pinned [stb_image](https://github.com/nothings/stb) implementation is private, with
no global `stbi_*` link symbols. It occupies a separate archive object, so callers
using only raw buffers/render textures do not link the decoder into their binary.
Unsupported formats may be decoded by the application and uploaded with
`create_texture`. Color/rotation/scale remain ordinary sprite properties regardless
of how the texture was created.

## Render textures

Create an offscreen RGBA8 image, render through the same `Renderer`, and use its
read-only `texture()` with sprites or direct texture draws:

```cpp
auto canvas = renderer.create_render_texture({320, 180});
renderer.begin(canvas); // Clears transparent black; default view is 320x180.
renderer.fill_rect({16, 16, 100, 60}, {255, 70, 100, 180});
renderer.draw(hero); // Existing sprite and font draw APIs work here too.
renderer.end(); // Submits offscreen work, without presenting the window.

simplegl::Sprite screen(canvas.texture());
screen.position = {20, 20};
screen.scale = {2, 2};
renderer.begin();
renderer.draw(screen);
renderer.end();
```

This follows SFML's general render-texture/texture/sprite model. The implementation
uses a single ES 3.0 framebuffer attached directly to GPU texture storage, sharing
the existing context. Switching targets/end automatically submits earlier draws;
there is no separate `display()` operation, image copy, or CPU/GPU round trip.
New image contents are undefined until cleared or fully drawn. `begin(canvas)`
clears; `set_target(canvas)` preserves contents. During a frame, `reset_target()`
selects the window without clearing it. `clear(color)` clears the entire active
color buffer and optional depth buffer, regardless of the 2D clip rectangle.
`end()` selects the window again and only presents if the final draw target was
the window. A frame's statistics include all targets used within that frame.

Automatic views follow target size. Custom views, clip and blend persist across
target switches; reset/change them when a pass requires different settings.
`target_size()` reports active pixel dimensions; `framebuffer_size()` continues to
report the window drawable. All texture regions/readback use a top-left origin,
including textures rendered offscreen. Transparent layers keep premultiplied RGB
on the GPU, so nesting layers, tinting and linear filtering avoid double alpha.
`Blend::opaque` replaces pixels; `alpha` composites and `additive` sums contributions.

For 3D, create with `{.depth_buffer = true}` and use `Renderer3D` in that frame;
the window itself can remain depth-free. Render textures allocate no depth buffer
unless requested. There is no MSAA, stencil, or mipmap storage in this API.
The RGBA8 attachment costs `width * height * 4` logical GPU bytes; optional 24-bit
depth is commonly padded by the driver. No CPU image or additional batching buffer
is retained. Reuse targets instead of reallocating every frame. Recreate with
`canvas = renderer.create_render_texture(new_size)` when resizing, and reattach
sprites because replacement destroys the previous texture.

Use `canvas.read_pixels(destination)` explicitly when the CPU needs the image,
inside or outside a frame. It returns top-to-bottom, straight RGBA8 pixels,
flushes pending draws, and restores the previous target. `renderer.read_pixels`
reads the active target during a frame; window framebuffer channels are returned
unchanged. Both synchronize with the GPU; normal
compositing stays entirely on the GPU. Byte alpha means unpremultiplication can
lose RGB precision at low alpha. Additive colors outside straight RGBA8's range
can saturate on readback.

Sampling the active render texture throws; use two targets and alternate them for
feedback/ping-pong passes. Targets are move-only and retain the context. Moving
preserves active target state and the `texture()` reference; destroying an active
target flushes earlier commands and selects the window. Targets from another
renderer/context are rejected. All use and destruction stays on the main thread.

```sh
cmake --build build/release --target simplegl_render_texture
./build/release/simplegl_render_texture
./build/release/simplegl_render_texture --image assets/hero.png
./build/release/simplegl_render_texture --hidden --frames 3
```

The example draws transformed/tinted sprites into a 320x180 canvas, then reuses
that canvas at different scales, rotations and tints. It needs no external assets;
`--image` optionally supplies a file texture instead of its raw checker pixels.

## Rendering and ownership rules

- Use and destroy renderers/textures on the main thread. Debug assertions guard
  the draw path; setup and resource operations also check at runtime.
- Call `begin`, issue draws, then call `end`. `end` flushes and swaps only if
  the final target is the window; offscreen frames do not swap. Destroying
  a renderer with an unfinished frame abandons that frame.
- World coordinates grow right and down. Rotation uses clockwise radians.
  `origin` selects a normalized pivot inside the destination rectangle; the
  destination's position remains its unrotated top-left corner.
- Dimensions must be finite and nonnegative. Empty destinations are culled;
  camera/source rectangles must have positive dimensions. Use UV flips to mirror.
- The default view is one world unit per active target pixel. `set_view` changes
  the world rectangle mapped to the full target and persists across frames and
  target switches. `reset_view` restores the pixel view. Clipping uses target pixels.
- `framebuffer_size()` is refreshed at `begin` from the actual EGL surface,
  including high-DPI scaling. A hidden window's native drawable may defer a
  requested resize until the window is shown.
- Textures are move-only. They retain the context, so they can safely outlive
  their renderer. Release them promptly if you want its window/context freed.
  A texture belongs to exactly one renderer and cannot be drawn by another.
- Draws preserve submission order. Texture, view, clip, and blend changes flush
  when required. Updating, filtering, or destroying a texture submits earlier
  pending draws that use it before modifying the GPU object.
- Public pixel buffers use straight alpha and ordinary RGBA8. Offscreen GPU
  images use premultiplied alpha internally; sampling and readback convert as
  needed. Additive colors exceeding alpha can saturate on straight RGBA8 readback.
  There is no automatic sRGB conversion or color-management pipeline. `fill_rect`'s explicit color replaces
  `DrawOptions::tint`.
- The renderer owns its graphics state exclusively. Raw GL calls into its context
  are unsupported. SDL's event queue is shared; route events by `window_id()` if
  your application uses several windows.
- On Linux, check `vsync_enabled()` and add application-side pacing if needed.
  The browser callback is already display-paced.
- Setup/resource failures throw `std::runtime_error`. Invalid arguments throw
  `std::invalid_argument`; frame misuse throws `std::logic_error`. Exceptions are
  for errors, not normal render-loop control flow.

## Performance choices

- One draw call per adjacent texture/state batch, up to the configured capacity.
  Overflow flushes automatically without dropping sprites or growing storage.
- Solid batches upload **28 bytes** per rectangle for a six-float affine transform
  and four byte-sized color channels. Textured batches upload **44 bytes** per
  quad, including a four-float UV rectangle. Fills following a sprite or glyph
  can share its textured batch, preserving painter order without another draw.
  The shader generates four strip vertices using `gl_VertexID`.
- The fixed staging buffer is allocated once without initialization. At the
  default capacity of 4096, CPU instance storage is **180,224 bytes (176 KiB)**.
  Normal draws and state changes do not allocate C++ heap storage.
- No trigonometry for unrotated sprites. Off-view transformed bounds, zero-size
  rectangles, and alpha-zero draws with alpha/additive blending are culled before
  upload. Opaque draws retain alpha-zero pixels correctly.
- Each batch replaces the GPU stream buffer with its used bytes in a single
  upload. Drivers can retain additional backing allocations for in-flight work.
- Textures retain no CPU pixel copy and support subregion updates. A base RGBA8
  texture costs `width * height * 4` GPU bytes before driver padding/metadata.
- Ordinary 2D windows request no depth, stencil, or multisample buffer. A depth
  buffer is requested explicitly for 3D windows.
- Modern C++ is used where it helps ownership, bounded data access, or avoids
  work: moves, `std::span`, `make_unique_for_overwrite`, and compile-time layout
  checks. Resource creation retains a shared context; draws do not increment
  reference counts. There are no virtual draw interfaces or global sprite buffers.

Grouping assets in an atlas reduces texture switches while preserving painter
order. Smaller batches reduce staging RAM but increase draw calls. Overdraw and
texture bandwidth still depend on your content; the library cannot optimize them
away automatically.

## Tests and measurements

On the current desktop:

```sh
ctest --test-dir build/release --output-on-failure
./build/release/simplegl_benchmark
```

Headless X11 with Mesa software rendering:

```sh
xvfb-run -a env SDL_VIDEO_DRIVER=x11 LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=2 \
    MESA_GLES_VERSION_OVERRIDE=3.0 \
    ctest --test-dir build/release --output-on-failure
```

GCC AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
cmake -S . -B build/debug -G "Unix Makefiles" -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_BUILD_TYPE=Debug -DSIMPLEGL_SANITIZERS=ON
cmake --build build/debug --parallel
env SDL_VIDEO_DRIVER=x11 ASAN_OPTIONS=detect_leaks=1 \
    ctest --test-dir build/debug --output-on-failure
```

The integration test checks rendered pixels, transparency order, capacity
boundaries, UVs, clipping, transforms, resizing, resource lifetimes, independent
contexts, errors, and C++ allocation counts. It briefly shows a small window to
exercise native resize. Allocation instrumentation runs in the non-ASan build so
that it does not replace the sanitizer's memory operators.

The local software graphics stack has a separately reproduced 112-byte
LeakSanitizer report; hardware leak checking passes. The validation record
includes the standalone SDL/GLES reproducer and distinguishes these results.

`read_pixels` is a diagnostic API that flushes and synchronizes with the GPU.
Avoid it during gameplay. Benchmark submission time includes driver stalls;
synchronized total time includes presentation and final readback. Neither is a
GPU-only measurement. See [the validation record](docs/validation.md) for measured
results and limitations.

## Binary size

`simplegl` builds as a static library. SDL is shared by default, so a small
executable still requires the installed SDL, GLES/EGL, and C++ runtime libraries.
Shared-library dependencies must be included when evaluating distribution size.

For a static SDL3 library, configure a separate build with
`-DSIMPLEGL_STATIC_SDL=ON`. This includes SDL code in the executable, but still
uses system graphics/window/audio dependencies required by that SDL build. A
custom SDL build with unused subsystems disabled can reduce this further.

`SIMPLEGL_OPTIMIZE_SIZE=ON` enables `-Os`, function/data sections, and linker
garbage collection. `SIMPLEGL_ENABLE_IPO=ON` enables checked GCC link-time
optimization. Keep symbols in build artifacts; strip a separate distribution copy:

```sh
strip --strip-unneeded -o build/release/simplegl_demo.stripped \
    build/release/simplegl_demo
stat -c '%n %s bytes' build/release/simplegl_demo.stripped
```

## Reference projects and licensing

The supplied `sdl3-cross` project informed the SDL/ES setup and instanced-sprite
approach. SFML 3.1.0 informed the use of small graphics value types and explicit
resource ownership. This is a new implementation, not a copy of either engine.
It does not depend on SFML or GLM. Its optional text module uses FreeType.

simplegl's own code is [MIT licensed](LICENSE). SDL3 has its own zlib license;
retain its license notice when redistributing SDL, including a static build.
Miniaudio offers public-domain/MIT-0 licensing and its bundled stb_vorbis provides
its own public-domain/MIT terms. Audio installations include both upstream notices.
The text module includes FreeType's license notices on install. Portions of this
software are copyright © 1996–2026 The FreeType Project (www.freetype.org).
All rights reserved. The bundled Comic Sans MS font and Sarge viewer fixture
retain their own licensing terms. The library installation excludes these test assets.
The 3D module installs the fastgltf, simdjson, and simdutf licenses. The
example GLB meshes are original simplegl assets under the project's MIT license.
