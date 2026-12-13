#include "pong_game.hpp"

#include <simplegl/simplegl.hpp>
#include <simplegl/font.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

#include <charconv>
#include <cstdio>
#include <exception>
#include <string_view>
#include <string>
#include <stdexcept>
#include <memory>
#include <vector>

#if defined(SIMPLEGL_PONG_AUDIO)
#include <simplegl/audio.hpp>
#include <numbers>
#endif

namespace {
using simplegl::Color;
using simplegl::Renderer;
constexpr Color background{12, 18, 28, 255};
constexpr Color muted{62, 80, 101, 255};
constexpr Color ink{224, 235, 245, 255};
constexpr Color cyan{76, 211, 238, 255};
constexpr Color orange{255, 174, 91, 255};

#if defined(SIMPLEGL_PONG_AUDIO)
simplegl::Sound tone(simplegl::AudioEngine& audio, float frequency, float seconds) {
    const auto rate = audio.sample_rate();
    std::vector<float> samples(static_cast<std::size_t>(static_cast<float>(rate) * seconds));
    for (std::size_t frame = 0; frame < samples.size(); ++frame) {
        const float time = static_cast<float>(frame) / static_cast<float>(rate);
        // A short attack/release envelope avoids clicks at effect boundaries.
        const float envelope = std::min({1.0f, time * 500, (seconds - time) * 150});
        samples[frame] = 0.2f * envelope * std::sin(2 * std::numbers::pi_v<float> * frequency * time);
    }
    return audio.create_sound(samples, 1, rate);
}

struct GameAudio {
    simplegl::AudioEngine engine;
    simplegl::Sound paddle{tone(engine, 660, 0.045f)};
    simplegl::Sound wall{tone(engine, 440, 0.035f)};
    simplegl::Sound point{tone(engine, 220, 0.16f)};

    static void replay(simplegl::Sound& sound) {
        sound.stop();
        sound.play();
    }
};
#endif

struct GameFonts {
    static constexpr std::u32string_view letters = U"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    simplegl::Font title;
    simplegl::Font body;
    simplegl::Font small;
    simplegl::Font score;

    GameFonts(Renderer& renderer, const char* path)
        : title(renderer, path, {.pixel_size = 28, .characters = letters}),
          body(renderer, path, {.pixel_size = 20, .characters = letters}),
          small(renderer, path, {.pixel_size = 14, .characters = letters}),
          score(renderer, path, {.pixel_size = 44, .characters = U"0123456789"}) {}
};

void centered_text(Renderer& renderer, const simplegl::Font& font, std::string_view message,
                   float y, Color color) {
    const float width = font.measure(message).size.x;
    font.draw(renderer, message, {(pong::width - width) / 2, y}, color);
}

void save_frame(Renderer& renderer, const char* path) {
    const auto size = renderer.framebuffer_size();
    std::vector<Color> pixels(static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height));
    renderer.read_pixels(pixels); // Diagnostic only; never used during normal gameplay.
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
        SDL_CreateSurfaceFrom(size.width, size.height, SDL_PIXELFORMAT_RGBA32,
                              pixels.data(), size.width * static_cast<int>(sizeof(Color))), SDL_DestroySurface);
    if (!surface || !SDL_SaveBMP(surface.get(), path)) {
        throw std::runtime_error(std::string("saving Pong screenshot: ") + SDL_GetError());
    }
}

void draw(Renderer& renderer, const pong::Game& game, const GameFonts& fonts, const char* screenshot) {
    renderer.begin(background);
    renderer.set_view({0, 0, pong::width, pong::height});
    renderer.set_blend(simplegl::Blend::opaque);
    renderer.fill_rect({24, pong::court_top - 3, 912, 3}, muted);
    renderer.fill_rect({24, pong::court_bottom, 912, 3}, muted);
    for (float y = pong::court_top + 12; y < pong::court_bottom; y += 24) {
        renderer.fill_rect({pong::width / 2 - 2, y, 4, 12}, muted);
    }
    renderer.fill_rect({pong::left_x, game.left_y, pong::paddle_width, pong::paddle_height}, cyan);
    renderer.fill_rect({pong::right_x, game.right_y, pong::paddle_width, pong::paddle_height}, orange);
    renderer.fill_rect({game.ball.x - pong::ball_radius, game.ball.y - pong::ball_radius,
                        pong::ball_radius * 2, pong::ball_radius * 2}, ink);

    std::string_view message;
    if (game.state == pong::State::ready) message = "SPACE TO SERVE";
    else if (game.state == pong::State::paused) message = "PAUSED";
    else if (game.state == pong::State::finished) {
        message = game.left_score == pong::winning_score
            ? (game.two_players ? "PLAYER 1 WINS" : "YOU WIN")
            : (game.two_players ? "PLAYER 2 WINS" : "CPU WINS");
    }
    if (!message.empty()) renderer.fill_rect({240, 245, 480, 102}, background);

    // Geometry is opaque; glyph coverage needs alpha blending. Group text by
    // font atlas to keep the entire HUD to four text batches at these sizes.
    renderer.set_blend(simplegl::Blend::alpha);
    centered_text(renderer, fonts.title, "PONG", 10, ink);
    if (!message.empty()) centered_text(renderer, fonts.title, message, 253, ink);

    fonts.body.draw(renderer, game.two_players ? "PLAYER 1" : "YOU", {42, 62}, cyan);
    fonts.body.draw(renderer, game.two_players ? "PLAYER 2" : "CPU", {790, 62}, orange);
    if (!message.empty()) centered_text(renderer, fonts.body, "FIRST TO 7", 299, muted);
    centered_text(renderer, fonts.body,
        game.two_players ? "LEFT W S    RIGHT UP DOWN" : "MOVE W S OR UP DOWN", 535, ink);
    centered_text(renderer, fonts.small, "SPACE PLAY PAUSE   R RESET   TAB MODE   ESC QUIT", 570, muted);

    const char left_digit = static_cast<char>('0' + game.left_score);
    const char right_digit = static_cast<char>('0' + game.right_score);
    fonts.score.draw(renderer, std::string_view(&left_digit, 1), {378, 33}, cyan);
    fonts.score.draw(renderer, std::string_view(&right_digit, 1), {552, 33}, orange);
    if (screenshot) save_frame(renderer, screenshot);
    renderer.end();
}

} // namespace

int main(int argc, char** argv) {
    try {
        int frame_limit = 0;
        bool hidden = false;
        bool mute_audio = false;
        const char* font_override = nullptr;
        const char* screenshot = nullptr;
        for (int argument = 1; argument < argc; ++argument) {
            const std::string_view option(argv[argument]);
            if (option == "--hidden") hidden = true;
            else if (option == "--mute") mute_audio = true;
            else if (option == "--font" && argument + 1 < argc) font_override = argv[++argument];
            else if (option == "--screenshot" && argument + 1 < argc) screenshot = argv[++argument];
            else if (option == "--frames" && argument + 1 < argc) {
                const std::string_view value(argv[++argument]);
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), frame_limit);
                if (error != std::errc{} || end != value.data() + value.size() || frame_limit <= 0) {
                    std::fprintf(stderr, "--frames requires a positive integer\n");
                    return 2;
                }
            } else {
                std::fprintf(stderr, "usage: simplegl_pong [--mute] [--hidden] [--frames N] [--font FILE.ttf] [--screenshot FILE.bmp]\n");
                return 2;
            }
        }
        Renderer renderer({.title = "simplegl Pong | W/S or arrows | Space play/pause | Tab 2 players",
                            .size = {960, 600}, .batch_capacity = 1024,
                            .vsync = frame_limit == 0, .hidden = hidden});
        std::string font_path;
        if (font_override) font_path = font_override;
        else {
            const char* base = SDL_GetBasePath();
            if (!base) throw std::runtime_error(SDL_GetError());
            font_path = std::string(base) + "assets/COMIC.TTF";
        }
        GameFonts fonts(renderer, font_path.c_str());
        std::printf("Pong font: %.*s\n", static_cast<int>(fonts.body.family().size()), fonts.body.family().data());
        pong::Game game;
        if (frame_limit != 0) game.start_or_pause();

#if defined(SIMPLEGL_PONG_AUDIO)
        std::unique_ptr<GameAudio> audio;
        if (!mute_audio && !hidden && frame_limit == 0 && !screenshot) {
            try { audio = std::make_unique<GameAudio>(); }
            catch (const std::exception& error) {
                // An unavailable audio device should not prevent playing Pong.
                std::fprintf(stderr, "Pong audio disabled: %s\n", error.what());
            }
        }
#else
        (void)mute_audio;
#endif

        constexpr double step = 1.0 / 120;
        double accumulator = 0;
        auto previous_time = SDL_GetTicksNS();
        bool running = true;
        int frames = 0;
        while (running && (frame_limit == 0 || frames < frame_limit)) {
            const auto frame_start = SDL_GetTicksNS();
            SDL_Event event;
            while (renderer.poll_event(event)) {
                if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
                else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && !hidden) game.pause();
                else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                    switch (event.key.scancode) {
                    case SDL_SCANCODE_ESCAPE: running = false; break;
                    case SDL_SCANCODE_SPACE: game.start_or_pause(); break;
                    case SDL_SCANCODE_R: game.restart(); break;
                    case SDL_SCANCODE_TAB:
                        game.two_players = !game.two_players;
                        game.restart();
                        break;
                    default: break;
                    }
                }
            }
            if (!running) break;
            const auto* keys = SDL_GetKeyboardState(nullptr);
            float left_axis = static_cast<float>(keys[SDL_SCANCODE_S]) - static_cast<float>(keys[SDL_SCANCODE_W]);
            const float right_axis = static_cast<float>(keys[SDL_SCANCODE_DOWN]) -
                                     static_cast<float>(keys[SDL_SCANCODE_UP]);
            if (!game.two_players) left_axis += right_axis;

            // Bound catch-up work after a stalled window/drag. Finite smoke runs
            // advance deterministically at 60 frames per simulated second.
            const double elapsed = static_cast<double>(frame_start - previous_time) * 1e-9;
            previous_time = frame_start;
            accumulator += frame_limit != 0 ? 1.0 / 60 : std::min(elapsed, 0.1);
            while (accumulator >= step) {
#if defined(SIMPLEGL_PONG_AUDIO)
                const auto previous_ball = game.ball;
                const int previous_score = game.left_score + game.right_score;
#endif
                game.update(static_cast<float>(step), left_axis, right_axis);
#if defined(SIMPLEGL_PONG_AUDIO)
                if (audio) {
                    if (game.left_score + game.right_score != previous_score) GameAudio::replay(audio->point);
                    else if (previous_ball.vx * game.ball.vx < 0) GameAudio::replay(audio->paddle);
                    else if (previous_ball.vy * game.ball.vy < 0) GameAudio::replay(audio->wall);
                }
#endif
                accumulator -= step;
            }
            draw(renderer, game, fonts, screenshot);
            ++frames;
            if (screenshot) break;

            // Sleep instead of busy-waiting when the driver cannot provide vsync.
            if (frame_limit == 0 && !renderer.vsync_enabled()) {
                constexpr Uint64 frame_budget = 1'000'000'000 / 60;
                const auto spent = SDL_GetTicksNS() - frame_start;
                if (spent < frame_budget) SDL_DelayNS(frame_budget - spent);
            }
        }
        std::printf("Pong: %d frames, score %d-%d, %llu draw calls in last frame\n", frames,
                    game.left_score, game.right_score,
                    static_cast<unsigned long long>(renderer.stats().draw_calls));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Pong: %s\n", error.what());
        return 1;
    }
}
