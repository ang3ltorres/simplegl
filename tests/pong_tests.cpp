#include "pong_game.hpp"

#include <cstdio>
#include <stdexcept>

namespace {
void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
constexpr float step = 1.0f / 120;
}

int main() {
    try {
        pong::Game game;
        game.update(step, 1, 0);
        expect(game.state == pong::State::ready && game.ball.vx == 0, "serve waits for input");
        game.start_or_pause();
        expect(game.state == pong::State::playing && game.ball.vx > 0, "space serves");
        game.start_or_pause();
        const float paused_y = game.left_y;
        const float paused_x = game.ball.x;
        game.update(step, 1, 0);
        expect(game.left_y == paused_y && game.ball.x == paused_x, "pause freezes gameplay");
        game.start_or_pause();
        expect(game.state == pong::State::playing, "space resumes");

        game.two_players = true;
        for (int tick = 0; tick < 200; ++tick) game.update(step, -1, 1);
        expect(game.left_y == pong::court_top, "left paddle top bound");
        expect(game.right_y == pong::court_bottom - pong::paddle_height, "right paddle bottom bound");

        game.restart();
        game.start_or_pause();
        game.ball = {300, pong::court_top + pong::ball_radius + 1, 100, -300};
        game.update(step, 0, 0);
        expect(game.ball.vy > 0 && game.ball.y >= pong::court_top + pong::ball_radius, "top wall bounce");
        game.ball = {300, pong::court_bottom - pong::ball_radius - 1, 100, 300};
        game.update(step, 0, 0);
        expect(game.ball.vy < 0 && game.ball.y <= pong::court_bottom - pong::ball_radius, "bottom wall bounce");

        game.ball = {pong::left_x + pong::paddle_width + pong::ball_radius + 1,
                     game.left_y + pong::paddle_height / 2, -800, 0};
        game.update(step, 0, 0);
        expect(game.ball.vx > 0 && std::abs(game.ball.vy) < 0.01f, "center paddle rebound");
        expect(std::hypot(game.ball.vx, game.ball.vy) <= 850, "ball speed cap");
        game.ball = {pong::right_x - pong::ball_radius - 1,
                     game.right_y + 5, 500, 0};
        game.update(step, 0, 0);
        expect(game.ball.vx < 0 && game.ball.vy < 0, "edge paddle rebound");

        game.ball = {-pong::ball_radius - 1, 200, -320, 0};
        game.update(step, 0, 0);
        expect(game.right_score == 1 && game.state == pong::State::ready, "right player scores on miss");
        expect(game.ball.x == pong::width / 2 && game.ball.vx == 0, "point resets ball");
        game.start_or_pause();
        expect(game.ball.vx < 0, "serve goes toward the player who missed");

        game.left_score = pong::winning_score - 1;
        game.ball = {pong::width + pong::ball_radius + 1, 200, 320, 0};
        game.update(step, 0, 0);
        expect(game.left_score == pong::winning_score && game.state == pong::State::finished, "first to seven wins");
        game.update(step, 0, 0);
        expect(game.left_score == pong::winning_score, "finished match stops scoring");
        game.start_or_pause();
        expect(game.left_score == 0 && game.right_score == 0 && game.state == pong::State::playing,
               "space restarts a finished match");
        expect(game.two_players, "restart preserves opponent mode");

        game.two_players = false;
        game.ball.y = pong::court_bottom - 15;
        const float ai_before = game.right_y;
        game.update(step, 0, 0);
        expect(game.right_y > ai_before && game.right_y - ai_before <= 300 * step + 0.001f,
               "AI tracks ball with bounded speed");
        game.pause();
        expect(game.state == pong::State::paused, "focus loss can pause gameplay");
        std::puts("PASS Pong serves, pause, bounds, wall/paddle collisions, scoring, win, restart, and AI");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
