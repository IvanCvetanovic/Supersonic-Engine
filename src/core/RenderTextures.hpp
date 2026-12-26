#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entt.hpp>

#include "core/Components.hpp"
#include "renderer/Frustum.hpp"

namespace Supersonic {

// The CPU half of render-to-texture (HP3): which cameras want a picture of their own, what it is called, when it is drawn and whether anything would show it. Pure: nothing here
// is state and no tick, hash or aim test reads any of it. renderer/RenderTextureTargets does the drawing.
//
// A camera with a `targetTexture` draws into a picture instead of the screen. A material, a HUD image or a screen overlay quad names the picture "rt:<name>".
namespace RenderTextures {

inline constexpr std::string_view kPrefix = "rt:";
inline constexpr std::size_t kMaxNameLength = 64;
// The budget: this many targets, each side held to kMinSide..kMaxSide, and this many pixels in all (one 1080p frame's worth). A name over it gets no target.
inline constexpr std::size_t kMaxTargets = 4;
inline constexpr uint32_t kMinSide = 16;
inline constexpr uint32_t kMaxSide = 2048;
inline constexpr uint64_t kMaxPixels = 2048ull * 1024ull;

// Whether a texture path names a render texture and not a file.
bool IsPath(std::string_view path);
// The name in such a path, empty when it is not one.
std::string_view NameOf(std::string_view path);
// [A-Za-z0-9_.-], 1 to kMaxNameLength of them.
bool ValidName(std::string_view name);
// The name a camera's targetTexture means: a leading "rt:" is stripped. Empty when the camera has none or it is not a valid name.
std::string CameraName(std::string_view targetTexture);

// One picture a frame may draw.
struct Target {
    std::string name;
    // The camera that draws it: of the cameras sharing the name, the one that is enabled and active with the highest priority. entt::null when none is (the picture keeps what it has).
    entt::entity camera{entt::null};
    bool drawn{false};
    uint32_t width{0};     // held to kMinSide..kMaxSide
    uint32_t height{0};
    uint32_t interval{1};  // at least 1
    bool followsMain{false};
    int32_t priority{0};
};

enum class Refusal { BadName, TooMany, OverBudget };
struct Refused {
    std::string name;   // the camera's targetTexture as written, when the name is bad
    Refusal why{Refusal::BadName};
};

// The targets of a registry, in draw order (priority, then name). Cameras that share a name share one target. The budget goes to the targets that are drawn (an enabled, active
// camera) first, then to those only keeping a picture, each by priority; a name that does not fit is left out, and every refusal is reported into `refused` when given.
std::vector<Target> Select(const entt::registry& registry, std::vector<Refused>* refused = nullptr);

// Whether a target that something shows is drawn in frame `frame`: it never was, or `interval` frames (at least 1) have passed since `lastDrawn`.
bool Due(bool everDrawn, uint64_t frame, uint64_t lastDrawn, uint32_t interval);

// The view a target camera makes: its own pose (or the presented main view's when it follows it), its own lens and mask, and the aspect of the picture.
CameraComponent View(const CameraComponent& camera, const Target& target, const CameraComponent& presentedMain);

// What a view would draw, for Sampled.
struct SampleView {
    Frustum frustum;
    uint32_t layerMask{kAllRenderLayers};
};
// For each id in `ids`, whether a renderable wearing it is seen by one of `views` (visible, active, on a layer of its mask, inside its frustum), or an active particle
// emitter wears it.
std::vector<bool> Sampled(const entt::registry& registry, std::span<const SampleView> views, std::span<const uint32_t> ids);

} // namespace RenderTextures
} // namespace Supersonic
