#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/Components.hpp"

namespace Supersonic {

// Which cameras a frame is drawn through (HP2). The MAIN camera is FindPrimaryCamera's (core/EcsUtils.hpp). A camera with a `targetTexture` draws into a picture and is neither
// (core/RenderTextures.hpp, HP3). Every other active, enabled camera whose clear mode is not Colour is
// an OVERLAY: it is drawn over the main one, in the same target, from the main camera's pose and aspect through its own lens (projection, field of view, near and far plane),
// drawing the layers of its own mask. Presentation only: nothing here is state, and no tick, hash or aim test reads an overlay camera.
namespace CameraViews {

// How many overlay views one frame draws: the highest priorities when a scene has more.
inline constexpr std::size_t kMaxOverlayViews = 4;

// Whether a camera of `cameraMask` draws a renderable of `renderableLayers`.
constexpr bool Draws(uint32_t renderableLayers, uint32_t cameraMask) { return (renderableLayers & cameraMask) != 0; }

// The overlay cameras of a frame whose main camera is `main`, in draw order: priority ascending, then EntityIds::Before. `dropped` (may be null) is set to how many were left
// out over kMaxOverlayViews. Empty when there is none.
std::vector<entt::entity> Overlays(const entt::registry& registry, entt::entity main, std::size_t* dropped = nullptr);

// The view an overlay camera makes: the pose and aspect of the main camera as the frame presents it, the lens, mask and clear mode of the overlay. The overlay camera's own
// position and angles are not read.
CameraComponent Compose(const CameraComponent& presentedMain, const CameraComponent& overlay);

// Compose for every overlay of `main`, in draw order: what the renderer takes. Empty when `main` is null. `dropped` as for Overlays.
std::vector<CameraComponent> ComposeOverlays(const entt::registry& registry, entt::entity main, const CameraComponent& presentedMain,
                                             std::size_t* dropped = nullptr);

// What the editor's camera list says a camera does (HP2).
enum class Role { Main, Overlay, NotDrawn, Disabled, SwitchedOff, Texture };
struct ListedCamera {
    entt::entity entity{entt::null};
    Role role{Role::NotDrawn};
};
// Every camera of the registry: the main one first, then the overlays in draw order, then the rest by stable id.
std::vector<ListedCamera> List(const entt::registry& registry);
const char* RoleName(Role role);
// A layer mask for a person: "all", "none", or the bits set, as "0, 3".
std::string LayerList(uint32_t mask);

} // namespace CameraViews
} // namespace Supersonic
