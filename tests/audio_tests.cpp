#include <simplegl/audio.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Exception, class Function>
void expect_throw(Function&& operation, const char* message) {
    try { std::forward<Function>(operation)(); }
    catch (const Exception&) { return; }
    throw std::runtime_error(message);
}

float energy(std::span<const float> samples) {
    float total = 0;
    for (float sample : samples) {
        expect(std::isfinite(sample), "mixed samples must be finite");
        total += sample * sample;
    }
    return total / static_cast<float>(samples.size());
}

void file_playback(const char* name, bool streaming) {
    simplegl::AudioEngine audio({.device = false});
    const std::string path = std::string(SIMPLEGL_AUDIO_FIXTURES) + '/' + name;
    auto sound = audio.load_sound(path.c_str(), {.streaming = streaming});
    expect(std::abs(sound.duration_seconds() - 0.1f) < 0.005f, "fixture duration is 100 ms");
    expect(!sound.is_playing(), "new sounds start paused");
    sound.play();
    std::array<float, 960> output{}; // 10 ms of stereo at 48 kHz.
    audio.render(output);
    expect(energy(output) > 0.0001f, "file must decode to a non-silent signal");
    expect(sound.position_seconds() > 0, "playback cursor advances");
    sound.pause();
    const float paused_position = sound.position_seconds();
    audio.render(output);
    expect(energy(output) < 1e-9f, "paused sound is silent");
    expect(sound.position_seconds() == paused_position, "pause retains cursor");
    sound.play();
    audio.render(output);
    expect(energy(output) > 0.0001f, "resume produces samples");
    sound.stop();
    sound.play();
    // A seek is applied when the graph processes the voice, not necessarily
    // immediately on the control thread. Check the resulting cursor/output.
    audio.render(output);
    expect(sound.position_seconds() < 0.025f, "stop rewinds playback");
    sound.seek_seconds(0.04f);
    audio.render(output);
    expect(sound.position_seconds() >= 0.039f && sound.position_seconds() < 0.07f, "seek changes cursor");
    for (int block = 0; block < 20; ++block) audio.render(output);
    expect(sound.at_end(), "non-looping sound reaches EOF");
    sound.play();
    audio.render(output);
    expect(energy(output) > 0.0001f && !sound.at_end(), "play replays an ended sound");
    sound.set_looping(true);
    expect(sound.is_looping(), "loop state");
    for (int block = 0; block < 30; ++block) audio.render(output);
    expect(!sound.at_end() && energy(output) > 0.0001f, "looping continues past file duration");
    std::printf("PASS %s %s playback, pause, resume, stop, seek, EOF, replay, loop\n",
                name, streaming ? "streamed" : "decoded");
}

void pcm_and_lifetimes() {
    simplegl::AudioEngine audio({.device = false});
    std::vector<float> samples(4800, 0.25f);
    auto sound = audio.create_sound(samples, 1, 48000);
    std::fill(samples.begin(), samples.end(), 0.0f); // Mixer owns its own copy.
    sound.set_looping(true);
    sound.play();
    std::array<float, 960> output{};
    audio.render(output);
    const float original_energy = energy(output);
    expect(original_energy > 0.01f, "PCM copy survives source modifications");
    sound.set_volume(0.5f);
    audio.render(output);
    expect(std::abs(energy(output) / original_energy - 0.25f) < 0.01f, "per-voice volume");
    audio.set_volume(0.5f);
    audio.render(output);
    expect(std::abs(energy(output) / original_energy - 0.0625f) < 0.01f, "master volume");
    auto moved = std::move(sound);
    expect(!sound && moved, "move transfers voice ownership");
    expect_throw<std::logic_error>([&] { sound.play(); }, "moved-from sound must fail safely");
    moved.pause();

    // Several voices mix together, independently of the renderer/window.
    audio.set_volume(1);
    auto first = audio.create_sound(std::vector<float>(4800, 0.1f), 1, 48000);
    auto second = audio.create_sound(std::vector<float>(4800, 0.2f), 1, 48000);
    first.play();
    second.play();
    audio.render(output);
    expect(std::abs(output[200] - 0.3f) < 0.001f, "concurrent voices add together");

    simplegl::Sound survivor;
    {
        simplegl::AudioEngine temporary({.device = false});
        survivor = temporary.create_sound(std::array<float, 4>{0, 0.1f, 0.2f, 0.1f}, 1, 48000);
    }
    survivor.play();
    survivor.pause();
    survivor.stop();
    survivor = std::move(first); // Release an old voice/context during move assignment.
    expect(!first && survivor, "move assignment retains the new context");

    simplegl::AudioEngine resampling({.channels = 1, .device = false});
    expect(resampling.channels() == 1 && resampling.sample_rate() == 48000, "configured mixer format");
    auto half_rate = resampling.create_sound(std::vector<float>(2400, 0.2f), 1, 24000);
    expect(std::abs(half_rate.duration_seconds() - 0.1f) < 0.001f, "PCM source rate controls duration");
    half_rate.play();
    std::array<float, 480> mono{};
    for (int block = 0; block < 8; ++block) resampling.render(mono);
    expect(!half_rate.at_end() && energy(mono) > 0.01f, "resampling preserves wall-clock duration");
    for (int block = 0; block < 5; ++block) resampling.render(mono);
    expect(half_rate.at_end(), "resampled sound ends after its duration");
    std::puts("PASS copied PCM, mixing, volume, moves, and resource lifetime");
}

void stereo_filter() {
    simplegl::AudioEngine audio({.device = false});
    const std::string path = std::string(SIMPLEGL_AUDIO_FIXTURES) + "/tone.wav";
    auto measure = [&](float cutoff, float pan) {
        auto sound = audio.load_sound(path.c_str(), {.low_pass_hz = cutoff});
        sound.set_pan(pan);
        sound.play();
        std::array<float, 9600> output{};
        audio.render(output);
        std::array<float, 2> power{};
        for (std::size_t i = 0; i < output.size(); ++i) power[i % 2] += output[i] * output[i];
        return power;
    };
    const auto left = measure(0, -1);
    const auto right = measure(100, 1);
    expect(left[0] > 0 && left[1] == 0 && right[1] > 0 && right[0] == 0, "stereo panning");
    expect(right[1] < left[0] * 0.5f, "low-pass attenuates the test tone");
    expect_throw<std::invalid_argument>([&] { (void)measure(24000, 0); }, "invalid cutoff");
    expect_throw<std::invalid_argument>([&] { (void)measure(0, 2); }, "invalid pan");
    std::puts("PASS stereo panning and low-pass filtering");
}

void validation() {
    expect_throw<std::invalid_argument>([] { simplegl::AudioEngine invalid({.sample_rate = 0}); }, "invalid rate");
    simplegl::AudioEngine audio({.device = false});
    expect_throw<std::invalid_argument>([&] { audio.set_volume(-1); }, "negative gain");
    expect_throw<std::invalid_argument>([&] { (void)audio.load_sound(nullptr); }, "null path");
    expect_throw<std::runtime_error>([&] { (void)audio.load_sound("/simplegl-does-not-exist.wav"); }, "missing file");
    expect_throw<std::runtime_error>([&] {
        const std::string path = std::string(SIMPLEGL_AUDIO_FIXTURES) + "/invalid.ogg";
        (void)audio.load_sound(path.c_str());
    }, "corrupt Ogg");
    expect_throw<std::invalid_argument>([&] { (void)audio.create_sound({}, 1, 48000); }, "empty PCM");
    expect_throw<std::invalid_argument>([&] {
        (void)audio.create_sound(std::array{std::numeric_limits<float>::quiet_NaN()}, 1, 48000);
    }, "nonfinite PCM");
    expect_throw<std::invalid_argument>([&] { std::array<float, 3> output{}; audio.render(output); }, "partial frame");
    auto sound = audio.create_sound(std::array<float, 4>{0, 0.1f, 0.2f, 0}, 1, 48000);
    expect_throw<std::invalid_argument>([&] { sound.seek_seconds(10); }, "seek outside sound");
    expect_throw<std::invalid_argument>([&] { sound.set_volume(2); }, "voice gain outside range");
    std::puts("PASS audio input validation");
}

} // namespace

int main() {
    static_assert(!std::is_copy_constructible_v<simplegl::Sound>);
    static_assert(std::is_nothrow_move_constructible_v<simplegl::Sound>);
    try {
        file_playback("tone.wav", false);
        file_playback("tone.flac", false);
        file_playback("tone.ogg", false);
        file_playback("tone.mp3", false);
        file_playback("tone.wav", true);
        file_playback("tone.flac", true);
        file_playback("tone.ogg", true);
        file_playback("tone.mp3", true);
        pcm_and_lifetimes();
        stereo_filter();
        validation();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
