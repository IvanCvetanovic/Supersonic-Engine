// A host that runs the real SupersonicApp with HUD images rewritten EVERY FRAME, the measurement card HK13 asks of the owner's machines: what an update costs a real GPU before and
// after it stopped waiting on the queue, and what a shrunk picture looks like with and without a mip chain. The suites hold that the update waits on nothing, that the pixels reach
// the screen and that each level is the CPU's; none of them can say what a real driver's queue drain costs, and a suite has no eyes.
//
//   hud_update_host --scene assets/scenes/MainScene.scene --frames 600 [--window 1920x1080] [--gpu-timers] [--fixed-step]
//   SUPERSONIC_HUD_HOST_SIZE=256     a picture's side in pixels (default 256)
//   SUPERSONIC_HUD_HOST_COUNT=1      how many pictures, each rewritten every frame (default 1)
//   SUPERSONIC_HUD_HOST_UPDATE=1     0: draw them and never update them (the control)
//   SUPERSONIC_HUD_HOST_MIPS=0       1: make them with a mip chain
//   SUPERSONIC_HUD_HOST_DRAW=0       the side each is drawn at on screen (default: its own size; 32 shows what mips are for)
//
// It prints one `[HudHost]` line at the end: the median and the worst wall time between two frames. It asserts nothing and is not in ctest. The store's calls are the ones a game
// makes, so the file builds against the tree before HK13 too (where mips are not offered and MIPS=1 is refused): copy it there to measure the "before".

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SupersonicApp.hpp"
#include "renderer/UIImageStore.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <vector>

namespace {

// getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the other way.
long envNumber(const char* name, long fallback) {
#ifdef _WIN32
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) != 0) return fallback;
    const long number = text != nullptr && *text != '\0' ? std::atol(text) : fallback;
    std::free(text);
    return number;
#else
    const char* text = std::getenv(name);
    return text != nullptr && *text != '\0' ? std::atol(text) : fallback;
#endif
}

// A store's Create with a chain where the store offers one; a template, so that the check is dependent and the file still compiles where it does not.
template <typename Store>
uint64_t createImage(Store& store, const uint8_t* pixels, uint32_t side, bool mips) {
    if constexpr (requires { store.Create(pixels, side, side, mips); }) {
        return store.Create(pixels, side, side, mips);
    } else {
        if (mips) std::cerr << "[HudHost] this tree's UIImageStore has no mip chains." << std::endl;
        return mips ? 0 : store.Create(pixels, side, side);
    }
}

// Stripes one pixel wide that move every frame: a stale picture is visible, and drawn small without a chain it shimmers.
void fill(std::vector<uint8_t>& pixels, uint32_t side, uint64_t frame) {
    for (uint32_t y = 0; y < side; ++y) {
        for (uint32_t x = 0; x < side; ++x) {
            uint8_t* p = pixels.data() + (static_cast<size_t>(y) * side + x) * 4u;
            p[0] = (x + frame) % 8 == 0 ? 255 : 0;
            p[1] = (y + frame) % 8 == 0 ? 255 : 0;
            p[2] = static_cast<uint8_t>(frame);
            p[3] = 255;
        }
    }
}

class HudUpdateLayer final : public Supersonic::EngineLayer {
public:
    HudUpdateLayer(uint32_t side, int count, bool update, bool mips, float draw)
        : m_side(side), m_count(count), m_update(update), m_mips(mips), m_draw(draw), m_pixels(static_cast<size_t>(side) * side * 4u) {}
    const char* Name() const override { return "HudUpdate"; }

    void OnUpdate(entt::registry& registry, float) override {
        using namespace Supersonic;
        const Clock::time_point now = Clock::now();
        if (m_haveLast) m_times.push_back(std::chrono::duration<double, std::milli>(now - m_last).count());
        m_last = now;
        m_haveLast = true;

        const auto* found = registry.ctx().find<UIImageStore*>();
        if (found == nullptr || *found == nullptr) return;
        UIImageStore& store = **found;
        fill(m_pixels, m_side, m_frame++);
        if (m_handles.empty()) {
            for (int i = 0; i < m_count; ++i) {
                const uint64_t handle = createImage(store, m_pixels.data(), m_side, m_mips);
                if (handle == 0) return;
                m_handles.push_back(handle);
                UIImageComponent image;
                image.offset = {24.0f + static_cast<float>(i) * (m_draw + 8.0f), 24.0f};
                image.size = {m_draw, m_draw};
                image.texture = handle;
                registry.emplace<UIImageComponent>(registry.create(), image);
            }
            return;
        }
        if (!m_update) return;
        for (const uint64_t handle : m_handles) store.Update(handle, m_pixels.data(), m_side, m_side);
    }

    void OnDetach(entt::registry&) override {
        if (m_times.empty()) {
            std::cout << "[HudHost] no frame was timed: run with --scene (a layer's OnUpdate runs in Play) and --frames N" << std::endl;
            return;
        }
        std::sort(m_times.begin(), m_times.end());
        std::cout << "[HudHost] " << m_handles.size() << " picture(s) of " << m_side << "x" << m_side << (m_update ? " updated every frame" : " never updated") << (m_mips ? ", with mips" : "")
                  << ": frame median " << m_times[m_times.size() / 2] << " ms, worst " << m_times.back() << " ms over " << m_times.size() << " frames" << std::endl;
    }

private:
    using Clock = std::chrono::steady_clock;
    uint32_t m_side;
    int m_count;
    bool m_update;
    bool m_mips;
    float m_draw;
    std::vector<uint8_t> m_pixels;
    std::vector<uint64_t> m_handles;
    std::vector<double> m_times;
    Clock::time_point m_last{};
    bool m_haveLast{false};
    uint64_t m_frame{0};
};

} // namespace

int main(int argc, char** argv) {
    using namespace Supersonic;
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        const long side = std::clamp(envNumber("SUPERSONIC_HUD_HOST_SIZE", 256), 1L, 4096L);
        const long draw = envNumber("SUPERSONIC_HUD_HOST_DRAW", 0);
        SupersonicApp app(options);
        app.PushLayer(std::make_unique<HudUpdateLayer>(static_cast<uint32_t>(side), static_cast<int>(std::clamp(envNumber("SUPERSONIC_HUD_HOST_COUNT", 1), 1L, 64L)),
                                                       envNumber("SUPERSONIC_HUD_HOST_UPDATE", 1) != 0, envNumber("SUPERSONIC_HUD_HOST_MIPS", 0) != 0,
                                                       static_cast<float>(draw > 0 ? draw : side)));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
