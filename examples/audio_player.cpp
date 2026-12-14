#include <simplegl/audio.hpp>

#include <charconv>
#include <chrono>
#include <cstdio>
#include <exception>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: simplegl_audio_player FILE.wav|FILE.ogg|FILE.mp3 [--stream] [--loop] [--muted] [--milliseconds N]\n");
        return 2;
    }
    try {
        simplegl::SoundOptions options;
        bool muted = false;
        int time_limit = 0;
        for (int argument = 2; argument < argc; ++argument) {
            const std::string_view option(argv[argument]);
            if (option == "--stream") options.streaming = true;
            else if (option == "--loop") options.looping = true;
            else if (option == "--muted") muted = true;
            else if (option == "--milliseconds" && argument + 1 < argc) {
                const std::string_view value(argv[++argument]);
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), time_limit);
                if (error != std::errc{} || end != value.data() + value.size() || time_limit <= 0) {
                    std::fprintf(stderr, "--milliseconds requires a positive integer\n");
                    return 2;
                }
            } else {
                std::fprintf(stderr, "unknown or incomplete option: %s\n", argv[argument]);
                return 2;
            }
        }
        simplegl::AudioEngine audio;
        audio.set_volume(muted ? 0.0f : 0.5f);
        auto sound = audio.load_sound(argv[1], options);
        std::printf("Playing %s (%.3f seconds, %s). Ctrl+C exits.\n", argv[1],
                    sound.duration_seconds(), options.streaming ? "streamed" : "decoded");
        sound.play();
        const auto start = std::chrono::steady_clock::now();
        while (!sound.at_end()) {
            if (time_limit != 0 && std::chrono::steady_clock::now() - start >=
                std::chrono::milliseconds(time_limit)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        sound.stop();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Audio: %s\n", error.what());
        return 1;
    }
}
