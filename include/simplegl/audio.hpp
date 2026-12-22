#pragma once

#include <cstdint>
#include <memory>
#include <span>

namespace simplegl {

struct AudioOptions {
    std::uint32_t sample_rate{48000};
    std::uint32_t channels{2};       // Mono or stereo output.
    bool device{true};              // False enables explicit offline mixing.
};

struct SoundOptions {
    bool streaming{false};          // Decode short effects once; stream long music.
    bool looping{false};
    float low_pass_hz{};           // Zero disables filtering. Otherwise below half the output rate.
};

namespace detail {
struct AudioState;
struct SoundState;
}

// A single playback voice. Load another voice to play a file simultaneously;
// miniaudio shares decoded file data within an engine. Streaming voices instead
// retain a small decode window. All sounds start paused.
class Sound final {
public:
    Sound() noexcept;
    ~Sound();
    Sound(Sound&&) noexcept;
    Sound& operator=(Sound&&) noexcept;
    Sound(const Sound&) = delete;
    Sound& operator=(const Sound&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept;
    void play();                    // Resume, or replay from zero if at the end.
    void pause();                   // Keep the cursor.
    void stop();                    // Pause and rewind.
    void seek_seconds(float seconds);
    void set_volume(float gain);    // Linear gain in [0, 1].
    void set_pan(float pan);        // Stereo balance from -1 (left) to +1 (right).
    void set_looping(bool looping);
    [[nodiscard]] bool is_playing() const;
    [[nodiscard]] bool at_end() const;
    [[nodiscard]] bool is_looping() const;
    [[nodiscard]] float duration_seconds() const;
    [[nodiscard]] float position_seconds() const;

private:
    friend class AudioEngine;
    explicit Sound(std::unique_ptr<detail::SoundState> state) noexcept;
    detail::SoundState& state() const;
    std::unique_ptr<detail::SoundState> state_;
};

// Independent from the window/renderer. Calls on these wrappers belong to one
// application control thread; miniaudio owns the playback/decode threads. Do not
// destroy or mutate the same Sound concurrently from another application thread.
// Sound retains the mixer/device, so it can safely outlive its AudioEngine.
// Invalid arguments throw std::invalid_argument, empty/wrong-mode operations
// throw std::logic_error, and backend/file failures throw std::runtime_error.
class AudioEngine final {
public:
    explicit AudioEngine(const AudioOptions& options = {});
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;
    AudioEngine(AudioEngine&&) = delete;
    AudioEngine& operator=(AudioEngine&&) = delete;

    // WAV, FLAC, Ogg Vorbis, and MP3 files. Loading is synchronous; do it
    // before latency-sensitive gameplay. File data is owned by the mixer.
    [[nodiscard]] Sound load_sound(const char* path, const SoundOptions& options = {});

    // Copy interleaved float PCM once. Source storage may be released on return.
    // Samples must be finite and normalized to [-1, 1].
    [[nodiscard]] Sound create_sound(std::span<const float> samples, std::uint32_t channels,
                                      std::uint32_t sample_rate);
    void set_volume(float gain);
    [[nodiscard]] std::uint32_t channels() const noexcept;
    [[nodiscard]] std::uint32_t sample_rate() const noexcept;

    // Offline engines only: fill interleaved f32 output with the mixed signal.
    // Output length must be a multiple of channels(). No allocation by this wrapper.
    void render(std::span<float> output);

private:
    std::shared_ptr<detail::AudioState> state_;
};

} // namespace simplegl
