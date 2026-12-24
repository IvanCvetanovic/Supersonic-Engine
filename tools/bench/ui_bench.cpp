// The HUD's draw pass, timed (card HK15, step 6): does a HUD spread over many layers cost anything a frame can feel? Each draw loop of UISystem::Render passes over
// its view once per layer, so 2,000 elements on 40 layers are examined 40 times each unless the loops bucket them by layer.
//
// Not in ctest: a timing has no pass or fail. Prints, for 1, 10 and 40 layers, the element visits (what [Counts] prints), the median milliseconds of UISystem::Render
// over 200 frames (a HUD of panels, labels and buttons, no device: ImGui builds the draw lists and nothing uploads them), the vertex count and an FNV-1a checksum of the
// vertex and index bytes, so a change that must not alter the picture can be checked against the run before it. The timings may move; the checksums must not.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target ui_bench && ./build/tools/bench/ui_bench

#include "core/Components.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"

#include <entt/entt.hpp>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr int kElements = 2000;
constexpr int kFrames = 200;

// 1,000 panels, 800 labels and 200 buttons in a grid over the screen, element i on layer i % layers.
void buildHud(entt::registry& registry, int layers) {
    for (int i = 0; i < kElements; ++i) {
        const auto entity = registry.create();
        const glm::vec2 offset(static_cast<float>(i % 40) * 48.0f, static_cast<float>((i / 40) % 50) * 21.0f);
        if (i % 2 == 0) {
            auto& panel = registry.emplace<UIPanelComponent>(entity);
            panel.offset = offset;
            panel.size = glm::vec2(44.0f, 18.0f);
        } else if (i % 10 == 1) {
            auto& button = registry.emplace<UIButtonComponent>(entity);
            button.label = "Go";
            button.offset = offset;
            button.size = glm::vec2(44.0f, 18.0f);
        } else {
            auto& text = registry.emplace<UITextComponent>(entity);
            text.text = "Item " + std::to_string(i);
            text.offset = offset;
            text.fontSize = 14.0f;
        }
        if (layers > 1) registry.emplace<UIOrderComponent>(entity).layer = i % layers;
    }
}

struct Frame {
    double ms{0.0};
    uint32_t visits{0};
    int vertices{0};
    uint64_t checksum{0};
};

Frame drawOnce(entt::registry& registry) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("hud", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    const auto before = std::chrono::steady_clock::now();
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    const auto after = std::chrono::steady_clock::now();
    ImGui::End();
    ImGui::Render();

    Frame frame;
    frame.ms = std::chrono::duration<double, std::milli>(after - before).count();
    if (const auto* counts = registry.ctx().find<UIDrawCounts>()) frame.visits = counts->elementVisits;
    uint64_t hash = 1469598103934665603ull;
    const auto fold = [&hash](const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        frame.vertices += commands->VtxBuffer.Size;
        fold(commands->VtxBuffer.Data, static_cast<size_t>(commands->VtxBuffer.size_in_bytes()));
        fold(commands->IdxBuffer.Data, static_cast<size_t>(commands->IdxBuffer.size_in_bytes()));
    }
    frame.checksum = hash;
    return frame;
}

} // namespace

int main() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1920.0f, 1080.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    io.IniFilename = nullptr;

    std::printf("ui_bench: %d elements, %d frames each, UISystem::Render only\n", kElements, kFrames);
    for (const int layers : {1, 10, 40}) {
        entt::registry registry;
        buildHud(registry, layers);
        for (int i = 0; i < 4; ++i) drawOnce(registry);   // the glyphs are baked and the atlas settles before anything is timed
        std::vector<double> times;
        Frame last;
        for (int i = 0; i < kFrames; ++i) {
            last = drawOnce(registry);
            times.push_back(last.ms);
        }
        std::nth_element(times.begin(), times.begin() + times.size() / 2, times.end());
        std::printf("  %2d layer(s): %8u element visits, %7.3f ms median, %d vertices, checksum %016llx\n", layers, last.visits, times[times.size() / 2],
                    last.vertices, static_cast<unsigned long long>(last.checksum));
    }
    ImGui::DestroyContext();
    return 0;
}
