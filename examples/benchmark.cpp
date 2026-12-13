#include <simplegl/simplegl.hpp>

#include <chrono>
#include <cstdio>
#include <exception>
#include <vector>

int main() {
    try {
        using Clock = std::chrono::steady_clock;
        constexpr int warmup_frames = 30;
        constexpr int measured_frames = 240;
        constexpr int sprite_count = 10000;
        simplegl::Renderer renderer({.title = "simplegl benchmark", .size = {640, 360},
                                     .vsync = false, .hidden = true});
        // Each sprite covers 2x2 pixels. This intentionally measures batching with
        // modest fill rate, not the cost of realistic game assets or heavy overdraw.
        const auto render = [&] {
            renderer.begin();
            for (int sprite = 0; sprite < sprite_count; ++sprite) {
                renderer.fill_rect({static_cast<float>((sprite % 200) * 3),
                                    static_cast<float>((sprite / 200) * 6), 2, 2},
                                   {100, 180, 230, 255});
            }
            renderer.flush();
        };
        std::vector<simplegl::Color> readback(
            static_cast<std::size_t>(renderer.framebuffer_size().width) *
            static_cast<std::size_t>(renderer.framebuffer_size().height));
        for (int frame = 0; frame < warmup_frames; ++frame) {
            render();
            renderer.read_pixels(readback); // Warm shader compilation and finish warmup work.
            renderer.end();
        }

        double submission_seconds = 0;
        const auto start = Clock::now();
        for (int frame = 0; frame < measured_frames; ++frame) {
            const auto before_submission = Clock::now();
            render();
            submission_seconds += std::chrono::duration<double>(Clock::now() - before_submission).count();
            // A final readback waits for earlier GPU work before stopping the timer.
            // Total time includes swaps and this readback; it is not GPU-only time.
            if (frame + 1 == measured_frames) renderer.read_pixels(readback);
            renderer.end();
        }
        const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        const auto& stats = renderer.stats();
        std::printf("GPU: %s\nAPI: %s\nVsync reported: %s\n", renderer.gpu_name(),
                    renderer.graphics_version(), renderer.vsync_enabled() ? "on" : "off");
        std::printf("%d sprites/frame; %d measured frames after %d warmup frames\n",
                    sprite_count, measured_frames, warmup_frames);
        std::printf("CPU submission wall time: %.3f ms/frame (includes driver stalls)\n",
                    submission_seconds * 1000 / measured_frames);
        std::printf("Total synchronized wall time: %.3f ms/frame\n", elapsed * 1000 / measured_frames);
        std::printf("Draw calls/frame: %llu; upload bytes/frame: %llu; CPU staging bytes: %zu\n",
                    static_cast<unsigned long long>(stats.draw_calls),
                    static_cast<unsigned long long>(stats.uploaded_bytes), renderer.staging_bytes());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
