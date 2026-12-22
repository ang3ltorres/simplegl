#include <simplegl/audio.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace simplegl {
namespace {

void check(ma_result result, const char* operation) {
    if (result != MA_SUCCESS) {
        throw std::runtime_error(std::string(operation) + ": " + ma_result_description(result));
    }
}

void validate_gain(float gain) {
    if (!std::isfinite(gain) || gain < 0 || gain > 1) {
        throw std::invalid_argument("audio gain must be finite and in [0, 1]");
    }
}

void validate_format(std::uint32_t channels, std::uint32_t rate) {
    if ((channels != 1 && channels != 2) || rate < 8000 || rate > 192000) {
        throw std::invalid_argument("audio requires 1 or 2 channels and a sample rate of 8000..192000 Hz");
    }
}

} // namespace

namespace detail {

struct AudioState {
    ma_engine engine{};
    ma_resource_manager resources{};
    bool initialized{};
    bool resources_initialized{};
    bool device{};

    ~AudioState() {
        if (initialized) ma_engine_uninit(&engine);
        if (resources_initialized) ma_resource_manager_uninit(&resources);
    }

    void process_jobs() {
        // Offline mixing has no deadline or worker thread. Finish queued decode
        // and seek work between small output blocks for deterministic rendering.
        ma_result result;
        while ((result = ma_resource_manager_process_next_job(&resources)) == MA_SUCCESS) {}
        if (result != MA_NO_DATA_AVAILABLE) check(result, "processing offline audio jobs");
    }
};

struct SoundState {
    explicit SoundState(std::shared_ptr<AudioState> owner) : audio(std::move(owner)) {}

    ~SoundState() {
        // Disconnect the node and wait for its processing before releasing data
        // or the retained engine. C structs never move after initialization.
        if (initialized) ma_sound_uninit(&sound);
        if (filter_initialized) ma_lpf_node_uninit(filter.get(), nullptr);
        if (buffer_initialized) ma_audio_buffer_uninit(&buffer);
    }

    std::shared_ptr<AudioState> audio;
    ma_sound sound{};
    std::unique_ptr<ma_lpf_node> filter;
    bool filter_initialized{};
    ma_audio_buffer buffer{};
    bool initialized{};
    bool buffer_initialized{};
    float duration{};
};

} // namespace detail

Sound::Sound() noexcept = default;
Sound::~Sound() = default;
Sound::Sound(Sound&&) noexcept = default;
Sound& Sound::operator=(Sound&&) noexcept = default;
Sound::Sound(std::unique_ptr<detail::SoundState> state) noexcept : state_(std::move(state)) {}
Sound::operator bool() const noexcept { return state_ != nullptr; }

detail::SoundState& Sound::state() const {
    if (!state_) throw std::logic_error("cannot use an empty or moved-from Sound");
    return *state_;
}

void Sound::play() {
    auto& sound = state().sound;
    if (ma_sound_at_end(&sound)) check(ma_sound_seek_to_pcm_frame(&sound, 0), "rewinding sound");
    check(ma_sound_start(&sound), "starting sound");
}

void Sound::pause() { check(ma_sound_stop(&state().sound), "pausing sound"); }

void Sound::stop() {
    auto& sound = state().sound;
    check(ma_sound_stop(&sound), "stopping sound");
    check(ma_sound_seek_to_pcm_frame(&sound, 0), "rewinding sound");
}

void Sound::seek_seconds(float seconds) {
    if (!std::isfinite(seconds) || seconds < 0 || seconds > duration_seconds()) {
        throw std::invalid_argument("seek position must be finite and within the sound duration");
    }
    check(ma_sound_seek_to_second(&state().sound, seconds), "seeking sound");
}

void Sound::set_volume(float gain) {
    validate_gain(gain);
    ma_sound_set_volume(&state().sound, gain);
}

void Sound::set_pan(float pan) {
    if (!std::isfinite(pan) || std::abs(pan) > 1) {
        throw std::invalid_argument("pan must be finite and in [-1, 1]");
    }
    ma_sound_set_pan(&state().sound, pan);
}

void Sound::set_looping(bool looping) { ma_sound_set_looping(&state().sound, looping ? MA_TRUE : MA_FALSE); }
bool Sound::is_playing() const { return ma_sound_is_playing(&state().sound) == MA_TRUE; }
bool Sound::at_end() const { return ma_sound_at_end(&state().sound) == MA_TRUE; }
bool Sound::is_looping() const { return ma_sound_is_looping(&state().sound) == MA_TRUE; }

float Sound::duration_seconds() const {
    return state().duration;
}

float Sound::position_seconds() const {
    float seconds = 0;
    check(ma_sound_get_cursor_in_seconds(&state().sound, &seconds), "reading sound position");
    return seconds;
}

AudioEngine::AudioEngine(const AudioOptions& options) {
    validate_format(options.channels, options.sample_rate);
    state_ = std::make_shared<detail::AudioState>();
    state_->device = options.device;
    auto config = ma_engine_config_init();
    config.channels = options.channels;
    config.sampleRate = options.sample_rate;
    config.noDevice = options.device ? MA_FALSE : MA_TRUE;
    if (!options.device) {
        auto resources = ma_resource_manager_config_init();
        resources.decodedFormat = ma_format_f32;
        resources.decodedSampleRate = options.sample_rate;
        resources.jobThreadCount = 0;
        resources.flags = MA_RESOURCE_MANAGER_FLAG_NO_THREADING;
        check(ma_resource_manager_init(&resources, &state_->resources), "initializing offline audio resources");
        state_->resources_initialized = true;
        config.pResourceManager = &state_->resources;
    }
    check(ma_engine_init(&config, &state_->engine), "initializing miniaudio");
    state_->initialized = true;
}

AudioEngine::~AudioEngine() = default;

Sound AudioEngine::load_sound(const char* path, const SoundOptions& options) {
    if (!path || *path == '\0') throw std::invalid_argument("sound path must not be empty");
    auto sound = std::make_unique<detail::SoundState>(state_);
    const auto cutoff = options.low_pass_hz;
    if (!std::isfinite(cutoff) || cutoff < 0 || cutoff >= 0.5f * static_cast<float>(sample_rate())) {
        throw std::invalid_argument("invalid low-pass cutoff");
    }
    const ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION |
        (cutoff > 0 ? MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT : 0) |
        (options.streaming ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE);
    check(ma_sound_init_from_file(&state_->engine, path, flags, nullptr, nullptr, &sound->sound),
          "loading sound file");
    sound->initialized = true;
    if (cutoff > 0) {
        auto& engine = state_->engine;
        sound->filter = std::make_unique<ma_lpf_node>();
        const auto config = ma_lpf_node_config_init(channels(), sample_rate(), cutoff, 2);
        check(ma_lpf_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, sound->filter.get()),
              "initializing low-pass filter");
        sound->filter_initialized = true;
        check(ma_node_attach_output_bus(&sound->sound, 0, sound->filter.get(), 0), "routing sound to filter");
        check(ma_node_attach_output_bus(sound->filter.get(), 0, ma_engine_get_endpoint(&engine), 0),
              "routing filter to mixer");
    }
    ma_sound_set_looping(&sound->sound, options.looping ? MA_TRUE : MA_FALSE);
    const auto length_result = ma_sound_get_length_in_seconds(&sound->sound, &sound->duration);
    if (length_result != MA_SUCCESS) {
        // Resource-manager streams use callback-based Vorbis decoding, which
        // cannot report duration. A temporary file-mode decoder can query the
        // Ogg granule position without decoding the whole track into memory.
        ma_decoder decoder;
        const auto config = ma_decoder_config_init(ma_format_f32, 0, sample_rate());
        check(ma_decoder_init_file(path, &config, &decoder), "opening audio metadata");
        ma_uint64 frames = 0;
        const auto result = ma_decoder_get_length_in_pcm_frames(&decoder, &frames);
        const auto rate = decoder.outputSampleRate;
        ma_decoder_uninit(&decoder);
        check(result, "reading audio metadata");
        sound->duration = static_cast<float>(frames) / static_cast<float>(rate);
    }
    return Sound(std::move(sound));
}

Sound AudioEngine::create_sound(std::span<const float> samples, std::uint32_t source_channels,
                                std::uint32_t source_rate) {
    validate_format(source_channels, source_rate);
    if (samples.empty() || samples.size() % source_channels != 0 ||
        !std::ranges::all_of(samples, [](float sample) {
            return std::isfinite(sample) && sample >= -1 && sample <= 1;
        })) {
        throw std::invalid_argument("PCM data must contain complete frames with finite samples in [-1, 1]");
    }
    auto sound = std::make_unique<detail::SoundState>(state_);
    auto config = ma_audio_buffer_config_init(ma_format_f32, source_channels,
        samples.size() / source_channels, samples.data(), nullptr);
    check(ma_audio_buffer_init_copy(&config, &sound->buffer), "copying PCM sound");
    sound->buffer_initialized = true;
    // ma_audio_buffer's config has no sample-rate member; set the data source's
    // native rate explicitly so the engine resamples it correctly when needed.
    sound->buffer.ref.sampleRate = source_rate;
    check(ma_sound_init_from_data_source(&state_->engine, &sound->buffer, MA_SOUND_FLAG_NO_SPATIALIZATION,
                                        nullptr, &sound->sound), "creating PCM sound");
    sound->initialized = true;
    sound->duration = static_cast<float>(samples.size() / source_channels) / static_cast<float>(source_rate);
    return Sound(std::move(sound));
}

void AudioEngine::set_volume(float gain) {
    validate_gain(gain);
    check(ma_engine_set_volume(&state_->engine, gain), "setting master volume");
}

std::uint32_t AudioEngine::channels() const noexcept { return ma_engine_get_channels(&state_->engine); }
std::uint32_t AudioEngine::sample_rate() const noexcept { return ma_engine_get_sample_rate(&state_->engine); }

void AudioEngine::render(std::span<float> output) {
    if (state_->device) throw std::logic_error("manual mixing requires an AudioEngine with device=false");
    const std::size_t channel_count = channels();
    if (output.size() % channel_count != 0) throw std::invalid_argument("audio output needs complete frames");
    const std::size_t block_samples = channel_count * 256;
    while (!output.empty()) {
        state_->process_jobs();
        const std::size_t count = std::min(output.size(), block_samples);
        check(ma_engine_read_pcm_frames(&state_->engine, output.data(), count / channel_count, nullptr), "mixing audio");
        output = output.subspan(count);
    }
    state_->process_jobs();
}

} // namespace simplegl
