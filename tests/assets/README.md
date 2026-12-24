# Test assets

If you have a licensed copy of Comic Sans MS, place it here as `COMIC.TTF`
before configuring. The examples and text tests can also use the system
DejaVu Sans or Liberation Sans. Override the choice with
`-DSIMPLEGL_PONG_FONT=/path/to/font.ttf`. The library itself needs no font file.

`gltf/` contains original fixtures for an external geometry buffer, node transforms,
normalized vertex colors and malformed input. The 3D tests also use the original
GLB meshes in `examples/assets/scene3d`. If you have the private viewer
fixture, place it here as `sarge.glb` to enable the optional viewer test.
Keep the private font and viewer fixture out of Git.

## Audio fixtures

`tone.wav`, `tone.flac`, `tone.ogg`, and `tone.mp3` are locally generated 100 ms mono 440 Hz sine waves,
48 kHz sample rate. They contain no downloaded recordings and may be used under
the project's MIT license. `invalid.ogg` is deliberately malformed input.

Regeneration requires FFmpeg as a developer tool, not a build/runtime dependency:

```sh
ffmpeg -f lavfi -i sine=frequency=440:sample_rate=48000:duration=0.1 \
    -ac 1 -c:a pcm_s16le tests/assets/tone.wav
ffmpeg -i tests/assets/tone.wav -c:a flac -fflags +bitexact tests/assets/tone.flac
ffmpeg -i tests/assets/tone.wav -c:a libvorbis -q:a 3 tests/assets/tone.ogg
ffmpeg -i tests/assets/tone.wav -c:a libmp3lame -q:a 5 tests/assets/tone.mp3
```
# Image fixtures

`images/checker.png`, `.bmp` and `.tga` are original 2x2 test images authored
locally: top row red/green, bottom row blue/white. PNG and TGA preserve white's
alpha of 128; the 24-bit BMP is opaque. `red.jpg` is an original uniform-red 8x8
JPEG generated from `red.ppm` using FFmpeg. The PPM is source data, not a supported
decoder format. `invalid.png` and `truncated.png` exercise error handling.

