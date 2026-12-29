# Validation record

## 2026-12-29 · Android, collision queries and rendering

Compared the library at `4613978` with `3d5bcd2` on the same machine.
Both NDK release builds (arm64-v8a and x86_64) and the WebAssembly
build completed. The Linux suite passed eight tests. The WebAssembly
suite passed the four tests that run under Node.

- `simplegl.physics` checks an actor moving from slot 128 to 127 after
  removal, distant and vertically separated neighbors, a resized capsule,
  padded sweeps and waking an idle character. The idle cases exercise
  an arriving collider excluded from ray casts, a remote character and
  the first jump and movement input after settling.
- A separate local comparison used 32 characters for 3,900 ticks on each
  of four height fields. It included a moving platform, a moving rail,
  capsule changes and restores. All 499,200 recorded character states
  matched with and without settled contact reuse. A separate 100,000
  randomized bounds queries returned the same ordered slots as a linear
  scan, including removals, bucket aliases and sweeps spanning all buckets.
- `simplegl.mesh3d` checks independent dissolve coverage within one batch,
  animated poses, renderer switches and the scope of texture sharing.
  Ten matched scenes on each of Linux and Android were pixel-identical
  after packing affine matrices and caching uniforms. For a fixed fleet
  view on Linux, program binds fell from 87 to 26, scalar and small-vector
  uniform calls from 792 to 355 and pose vectors from 23,469 to 19,563.
- The game used the same signed APK in an Android 17 x86_64 emulator
  and an Android 16 emulator running the ARM64 library through translation.
  Both used host graphics. The measurements cover CPU work and submission
  counts. Physical mobile GPU timing, power use and throttling remain open.

To repeat the committed checks with all components enabled, use the
[build guide](../README.md) and the optional fixture files, then run

```sh
cmake --build build --parallel
SDL_AUDIO_DRIVER=dummy xvfb-run -a ctest --test-dir build --output-on-failure
cmake --build build --target android
cmake --build build --target wasm
ctest --test-dir build/wasm --output-on-failure
```

## 2026-12-28 · Linux and WebAssembly

The GCC build passed the eight native tests under Xvfb with compression enabled.
Emscripten 7.0.5 built the same physics, mixer, compression and Pong logic checks.
All four passed through CTest and the SDK's Node emulator. A standalone audio test
caught a stack overflow on the original 64 KiB stack. The audio library now
propagates the larger stack requirement independently of physics.

Headless Chrome with SwiftShader ran the demo under WebGL 2 and reported
108 rendered objects in two draw calls. The installed-package consumer ran
on Linux and in Chrome. The browser audio tests passed with decoded and
streaming WAV, FLAC, Vorbis and MP3, and a silent Web Audio device advanced
both a streaming and a filtered voice. The game exercised all eleven maps.
The untextured minimap on Test Range caught a framebuffer feedback loop fixed
by detaching the sampled texture when binding a render target.

## Original measurements

Validated on 2026-12-02. These are local measurements, not portable performance
guarantees or a comparison against the reference projects.

## Environment

- x86-64 Linux, Intel Core i5-10400F, 12 logical CPUs.
- AMD Radeon RX 5500 XT, Mesa 26.0.8, radeonsi.
- GCC/G++ 15.2.0, CMake 4.2.3, SDL3 3.4.2.
- Native Wayland and X11; Xvfb with Mesa software rendering for headless tests.
- Driver context: OpenGL ES 3.2. A separate software run limited the advertised
  context to OpenGL ES 3.0. All library shaders/API calls target ES 3.0.

## Checks

| Check | Result |
| --- | --- |
| Release build, GCC warnings enabled | Passed without warnings |
| Hardware rendering integration suite, X11 | Passed |
| Hardware rendering integration suite, Wayland | Passed |
| Headless software integration suite, forced ES 3.0 | Passed |
| GCC AddressSanitizer + UndefinedBehaviorSanitizer, Radeon/X11 | Passed |
| LeakSanitizer with `detect_leaks=1`, Radeon/X11 | Passed, no suppressions |
| 20 warmed frames with C++ allocation instrumentation | Zero observed allocations |
| Installed CMake package, independent consumer build/run | Passed |
| Installed static SDL3 configuration, demo smoke run | Passed |

The suite reads pixels to verify capacity overflow, atlas orientation/regions,
UV flips, drawing order across texture switches, texture updates/destruction/moves,
filter changes, scissor clipping, alpha and additive blending, rotation and culling,
camera changes, native resize, independent contexts, and resource lifetime beyond
renderer destruction. It also exercises invalid input and frame-state handling.
The resize test drives the native event/presentation loop and uses a size above
the compositor's title-bar minimum.

### Software-driver leak-check limitation

LeakSanitizer on this machine's Mesa software rendering path reports two indirect
56-byte allocations after a draw (112 bytes total). The same report reproduces
with **only SDL3 and GLES, without linking simplegl**, using
`tests/diagnostics/mesa_leak_repro.cpp`. This isolates the report to the external
SDL/graphics stack; its exact allocation ownership remains unresolved. The
hardware sanitizer/leak-check run passes without disabling checks.

The diagnostic is intentionally excluded from the regular test target because
it demonstrates an external-stack failure:

```sh
g++ -std=c++20 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    tests/diagnostics/mesa_leak_repro.cpp -o build/mesa_leak_repro \
    $(pkg-config --cflags --libs sdl3 glesv2)
xvfb-run -a env SDL_VIDEO_DRIVER=x11 LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=2 \
    ASAN_OPTIONS=detect_leaks=1 ./build/mesa_leak_repro
```

## Batching benchmark

GCC Release build with `SIMPLEGL_OPTIMIZE_SIZE=ON` and
`SIMPLEGL_ENABLE_IPO=ON`, shared SDL3, hidden 640x360 window, reported vsync off.
Thirty warmup frames followed by 240 measured frames. Each frame draws 10,000
same-texture 2x2 rectangles with modest fill rate.

One recorded run:

```text
CPU submission wall time: 0.265 ms/frame (includes driver stalls)
Total synchronized wall time: 0.691 ms/frame
Draw calls/frame: 3
Upload bytes/frame: 440000
CPU staging bytes: 180224
```

The draw-call count and upload sizes follow from capacity/instance layout.
Timing varies with compositor scheduling, other desktop GPU work, and driver
behavior. Submission timing includes `begin`, sprite processing, and `flush`.
Total timing also includes presentation and a final framebuffer readback to wait
for submitted work. This is a batching workload, not a representative game scene,
a GPU-only timer, or a frame-rate promise.

## Binary size

GNU `strip --strip-unneeded` applied to separate distribution copies:

| Artifact | Bytes |
| --- | ---: |
| Demo executable, shared installed SDL3 | 39,216 |
| Demo executable, static installed SDL3 | 3,159,960 |
| `libsimplegl.a`, GCC LTO archive | 251,032 |

The demo's text/data/BSS sum before stripping was 28,864 bytes. The archive
contains GCC link-time intermediate data; its on-disk size is not the runtime
code size added to an executable.

The 39 KB executable excludes the shared SDL3, EGL/GLES dispatch libraries,
graphics drivers, C++ runtime, and their dependencies. Static SDL includes code
from the distribution's full SDL build, which has additional system dependencies;
it is not a fully static executable. Neither measurement includes game assets.

CPU staging is bounded by configured capacity. GPU stream storage has the same
logical capacity, but buffer orphaning lets the driver retain older allocations
while work is in flight. Driver memory, window buffers, texture padding, and
process RSS were not measured by this benchmark.

## Audio and CMake dependency update

The original rendering/binary baseline above remains a render-only measurement.
Audio is a separate `simplegl::audio` library, so render-only executables do not
link its implementation. The GCC size/LTO build of the new audio player was
236,712 bytes after GNU stripping. Its LTO archive was 2,741,244 bytes; archive IR
size is not runtime memory usage. OS audio backends and the C/C++ runtime remain
external dependencies.

Additional checks performed:

| Check | Result |
| --- | --- |
| WAV and Ogg Vorbis, decoded and streamed, actual offline sample output | Passed |
| Pause/resume, stop/rewind, seeking, EOF/replay, looping | Passed |
| Per-voice/master volume, concurrent mixing, copied PCM and source-rate conversion | Passed |
| Sound moves, retained mixer lifetime, invalid/corrupt inputs | Passed |
| Muted real-device Ogg streaming and looping | Passed |
| Muted real-device WAV streaming and looping | Passed |
| GCC ASan/UBSan/LeakSanitizer, complete three-test suite on Radeon/X11 | Passed |
| Complete suite with fetched static SDL3 and fetched miniaudio, software ES 3.0 | Passed |
| Source SDL fallback when package discovery is disabled (simulated missing installation) | Passed |
| Rebuild after dependencies and targets are already compiled | Ninja reports no work to do |
| Installed package with audio, independent consumer build and run | Passed |
| Installed package's shared SDL source fallback, independent consumer build and run | Passed |
| Installed fetched static SDL3 + simplegl/audio, independent consumer build and run | Passed |
| Pong linked with audio, 600-frame silent Wayland smoke run | Passed |

SDL3 3.4.2 and miniaudio 0.11.26 were fetched by CMake from immutable commit
archives. Both archives are pinned by SHA-256 in the dependency modules. The
Vorbis decoder comes from that same miniaudio archive. Tests use locally generated
100 ms tones, not downloaded recordings, and do not require FFmpeg at build time.

The SDL fallback was tested both by explicitly disabling system SDL reuse and by
setting `CMAKE_DISABLE_FIND_PACKAGE_SDL3=ON` while leaving automatic system reuse
enabled. A compatible installed SDL variant is preferred in the normal build.
Fetched SDL installation includes its own headers, library, package configuration,
and license. Consumers of installed simplegl reuse its compiled audio archive and
need not retrieve miniaudio again.

simplegl's C++ sources compile with the project's strict GCC warning flags.
One upstream SDL `SDL_string.c` const-qualifier warning was observed with GCC 15
in the shared-source consumer build; it did not prevent building or passing tests.

## TrueType and Comic Sans update

The text module uses FreeType 2.14.3, fetched by CMake from commit
`0a0221a1347e2f1e07c395263540026e9a0aa7c7`, with SHA-256 archive verification.
The private build registers only the TrueType driver, SFNT container module, and
grayscale renderer. Optional compression/image libraries and other font drivers
are not linked. Symbol inspection confirmed those three registered modules;
`ldd` on the font test showed no system FreeType/HarfBuzz/PNG/Brotli/zlib dependency.

Additional checks:

| Check | Result |
| --- | --- |
| Supplied `COMIC.TTF` family name | Comic Sans MS |
| GLES R8 coverage, RGB/alpha swizzles, tint, subregion updates, format guards | Passed |
| Proportional advances, line metrics, bearings, and actual antialiased glyph pixels | Passed |
| Explicit Unicode glyph sets, UTF-8 decoding, fallback, tabs, line breaks | Passed |
| Font moves, retained context lifetime, foreign-renderer rejection, invalid input/atlas overflow | Passed |
| Warmed core rendering with font measurement/drawing, 20 instrumented frames | Zero observed C++ heap allocations |
| Complete four-test suite, software ES 3.0 | Passed |
| Complete four-test suite, native Wayland | Passed |
| Complete four-test suite, GCC ASan/UBSan/LeakSanitizer on Radeon/X11 | Passed |
| Fetched SDL/miniaudio/FreeType build, complete software ES 3.0 suite | Passed |
| Installed `simplegl::text`, independent consumer including a rendered glyph | Passed |
| Pong, 600-frame Wayland smoke run | Passed; five draw calls per frame |
| Rebuild with existing dependency/object cache | No work to do |

At 32 pixels, Comic Sans's 95 printable ASCII glyphs used a `512 x 138` R8 atlas:
70,656 bytes of logical GPU texel storage, versus 282,624 bytes for equivalent
RGBA8 storage. FreeType's face/library and the CPU raster buffer are released
after baking; only glyph metrics, sparse kerning, and the GPU atlas remain.
The core sprite instance size remains 44 bytes.

Pong uses restricted character sets at four raster sizes and groups its labels
by font atlas. One opaque geometry batch plus four alpha-blended font batches
renders the HUD. The screenshot `build/pong-comic.png` was captured from the
actual game framebuffer and visually inspected. The Comic Sans file is copied
by CMake beside Pong and resolved relative to the executable, independently of
the working directory. It is not part of the installed library.

The earlier renderer size/timing figures are historical baseline measurements,
not a guarantee of current binary size after adding the core mask-texture API.

## glTF import and Sarge viewer

CMake builds fastgltf 1.0.2 with pinned simdjson 5.3.0 and simdutf 9.3.3.
The installed package links through the bundled static libraries. An independent
installed-package consumer loaded the converted cube GLB and drew it successfully.

The importer tests cover indexed GLB triangles, an external glTF buffer,
normalized vertex colors, a nonindexed triangle strip, nested transforms,
mirrored winding, and file errors. The 30-frame `simplegl.sarge` test loads and
draws the supplied GLB using the same viewer entry point as interactive runs.
The viewer submitted 37,384 triangles per frame, including the checkerboard,
and the framebuffer capture shows the model in its baked default pose.

All six tests passed with software OpenGL ES 3.0, native Wayland, and the GCC
ASan/UBSan/LeakSanitizer build on X11. The core-only build also passed.

## Core render textures and sprites (2026-12-03)

The core now provides `RenderTexture`, `Sprite`, and image-file loading, all through
`<simplegl/simplegl.hpp>` and `simplegl::simplegl`. The design takes inspiration
from SFML's texture/render-texture/sprite relationship; implementation is original
and uses the existing single ES 3.0 context and batching path.

CMake retrieves stb_image 2.34 from immutable stb commit
`6b5799bae8a1fe3792691ef4b72ae26434c3e799`, archive SHA-256
`87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9`.
Only PNG/JPEG/BMP/TGA decoders are enabled, with no HDR/float conversion paths.
The backend's `stbi_*` symbols are private. Symbol inspection confirmed that the
raw-pixel `simplegl_demo` executable does not link the decoder, while the new
file-capable `simplegl_render_texture` example does.

| Check | Result |
| --- | --- |
| Non-square offscreen image, direct/region sampling, scaling and vertical flips | Passed |
| Offscreen-to-offscreen rendering and top-left CPU readback | Passed |
| Pending batches, target switches, preserved image contents, clear ignoring clip | Passed |
| Target-sized default views and persistent custom views | Passed |
| Transparent nesting, RGB/alpha tint, colored clears and opaque replacement | Passed |
| FreeType glyph atlas rendered into a transparent offscreen target | Passed |
| Stable contained texture address across moves, active-target destruction, retained contexts | Passed |
| Empty/foreign targets, oversized/invalid creation, wrong readback sizes, feedback rejection | Passed |
| Core sprites: region, position, nonuniform scale, negative scale, rotation, normalized pivot, tint | Passed |
| PNG/JPEG/BMP/TGA loading, image orientation/alpha, missing/corrupt/truncated files | Passed |
| 3D into a non-square depth-enabled render texture on a depth-free window | Passed |
| Per-target depth validation, depth clearing, 3D-to-2D overlays | Passed |
| Warmed offscreen/sprite frames including target switching, 20 instrumented frames | Zero observed C++ heap allocations |
| Full five-test release suite on Radeon/X11 and native Wayland | Passed |
| Full five-test release suite on software ES 3.0 | Passed |
| Full five-test GCC ASan/UBSan/LeakSanitizer suite on Radeon/X11 | Passed |
| Core-only build with audio, text and 3D disabled; software ES 3.0 tests | Passed |
| Installed package consumer: file texture, sprite, offscreen mesh/text drawing and compositing | Passed |
| New example, native Wayland, file texture, 120 frames | Passed |
| Actual framebuffer screenshot, `build/render-texture.png` | Captured and visually inspected |

An intermittent pre-existing Wayland resize-test assumption became reproducible
with the expanded suite: initial decoration configuration sometimes overrode the
first resize request. Both SDL's window/pixel sizes and EGL correctly reported
180x64, instead of the requested 320x240. The test now reissues the request during
its bounded event/presentation loop only if SDL itself still reports the wrong
window dimensions. An EGL/viewport mismatch still fails; renderer behavior was
not changed to compensate for the test.

Offscreen color storage is immutable RGBA8 allocated directly on the GPU. Depth
is an optional 24-bit renderbuffer; there is no per-target CPU pixel image,
extra context, or separate staging buffer. Associated RGB on the GPU avoids
multiplying alpha twice when layers are reused. Explicit offscreen readback
converts to straight RGBA8, with the expected low-alpha quantization and possible
saturation of additive colors outside the straight RGBA8 range. Window readback
continues to return framebuffer channels unchanged. Sprite texture references
are non-owning and must remain valid; no per-draw ownership/reference-count work
is added. Sampling the active target throws instead of issuing an undefined GLES
feedback loop. Frame completion/target switching flushes work automatically;
there is no extra `display()` or CPU copy operation.
