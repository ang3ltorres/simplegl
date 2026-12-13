#pragma once

#include <algorithm>
#include <cmath>

// The game rules are independent of rendering, input devices, and wall clocks.
// This keeps the small example easy to test and the engine API unchanged.
namespace pong {

inline constexpr float width = 960;
inline constexpr float height = 600;
inline constexpr float court_top = 100;
inline constexpr float court_bottom = 520;
inline constexpr float paddle_width = 14;
inline constexpr float paddle_height = 88;
inline constexpr float left_x = 42;
inline constexpr float right_x = width - 42 - paddle_width;
inline constexpr float ball_radius = 7;
inline constexpr float paddle_speed = 420;
inline constexpr int winning_score = 7;

enum class State { ready, playing, paused, finished };

struct Ball {
    float x{width / 2};
    float y{(court_top + court_bottom) / 2};
    float vx{};
    float vy{};
};

struct Game {
    float left_y{(court_top + court_bottom - paddle_height) / 2};
    float right_y{left_y};
    Ball ball;
    int left_score{};
    int right_score{};
    State state{State::ready};
    bool two_players{};
    int serve_direction{1};
    int serve_number{};

    void reset_ball(int direction) noexcept {
        ball = {};
        serve_direction = direction;
        state = State::ready;
    }

    void restart() noexcept {
        // Preserve the chosen opponent when resetting the match.
        const bool keep_two_players = two_players;
        *this = Game{};
        two_players = keep_two_players;
    }

    void start_or_pause() noexcept {
        if (state == State::finished) restart();
        switch (state) {
        case State::ready:
            ball.vx = static_cast<float>(serve_direction) * 320;
            ball.vy = (++serve_number % 2 == 0) ? -155.0f : 155.0f;
            state = State::playing;
            break;
        case State::playing: state = State::paused; break;
        case State::paused: state = State::playing; break;
        case State::finished: break;
        }
    }

    void pause() noexcept {
        if (state == State::playing) state = State::paused;
    }

    void bounce_paddle(float paddle_y, int direction) noexcept {
        // Edge hits produce steeper returns. Cap the angle so the ball always
        // makes useful horizontal progress, and cap speed for fair gameplay.
        const float offset = std::clamp((ball.y - paddle_y - paddle_height / 2) /
                                        (paddle_height / 2), -1.0f, 1.0f);
        const float speed = std::min(std::hypot(ball.vx, ball.vy) * 1.06f, 850.0f);
        const float angle = offset * 0.95f;
        ball.vx = static_cast<float>(direction) * speed * std::cos(angle);
        ball.vy = speed * std::sin(angle);
    }

    // Call at 120 Hz. At the speed cap the ball moves less than its diameter
    // per step; crossing the paddle face is still checked to prevent tunneling.
    void update(float seconds, float left_axis, float right_axis) noexcept {
        if (state == State::paused || state == State::finished) return;

        left_y = std::clamp(left_y + std::clamp(left_axis, -1.0f, 1.0f) * paddle_speed * seconds,
                            court_top, court_bottom - paddle_height);
        if (two_players) {
            right_y += std::clamp(right_axis, -1.0f, 1.0f) * paddle_speed * seconds;
        } else if (state == State::playing) {
            // The AI has a speed limit and a small dead zone, rather than
            // teleporting to the ball or predicting a perfect interception.
            const float error = ball.y - (right_y + paddle_height / 2);
            if (std::abs(error) > 10) {
                right_y += std::clamp(error, -300 * seconds, 300 * seconds);
            }
        }
        right_y = std::clamp(right_y, court_top, court_bottom - paddle_height);
        if (state != State::playing) return;

        const float previous_x = ball.x;
        const float previous_y = ball.y;
        ball.x += ball.vx * seconds;
        ball.y += ball.vy * seconds;

        // Test the Y coordinate at the instant the ball crosses the paddle
        // face, not just its final Y position at the end of the physics step.
        const auto intercepts = [&](float face, float paddle_y) {
            const float fraction = (face - previous_x) / (ball.x - previous_x);
            const float hit_y = previous_y + (ball.y - previous_y) * fraction;
            return hit_y + ball_radius >= paddle_y && hit_y - ball_radius <= paddle_y + paddle_height;
        };
        const float left_face = left_x + paddle_width + ball_radius;
        const float right_face = right_x - ball_radius;
        if (ball.vx < 0 && previous_x >= left_face && ball.x <= left_face && intercepts(left_face, left_y)) {
            ball.x = left_face;
            bounce_paddle(left_y, 1);
        } else if (ball.vx > 0 && previous_x <= right_face && ball.x >= right_face &&
                   intercepts(right_face, right_y)) {
            ball.x = right_face;
            bounce_paddle(right_y, -1);
        }

        if (ball.y - ball_radius < court_top) {
            ball.y = 2 * (court_top + ball_radius) - ball.y;
            ball.vy = std::abs(ball.vy);
        } else if (ball.y + ball_radius > court_bottom) {
            ball.y = 2 * (court_bottom - ball_radius) - ball.y;
            ball.vy = -std::abs(ball.vy);
        }

        if (ball.x + ball_radius < 0) {
            ++right_score;
            reset_ball(-1);
        } else if (ball.x - ball_radius > width) {
            ++left_score;
            reset_ball(1);
        }
        if (left_score >= winning_score || right_score >= winning_score) state = State::finished;
    }
};

} // namespace pong
