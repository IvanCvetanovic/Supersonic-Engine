#pragma once

#include <entt/entt.hpp>

#include "core/Activation.hpp"
#include "core/CanonicalOrder.hpp"
#include "core/Components.hpp"

namespace Supersonic {

// Several systems want "the one active camera" or "the one directional light".
// Writing that as a view loop with a break at the end works, but the loop
// increment is then unreachable, which /W4 correctly flags. This expresses the
// intent directly.
template <typename View>
entt::entity FirstEntityOf(View&& view) {
    auto it = view.begin();
    return it == view.end() ? entt::null : *it;
}


// The first ACTIVE entity of a view: an entity that is switched off, or hangs under one, is skipped (core/Activation.hpp).
// What "the listener" is: the audio engine hears from the first camera that exists in the world.
template <typename View>
entt::entity FirstActiveEntityOf(const entt::registry& registry, View&& view) {
    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity entity : view) {
        if (!anyInactive || Activation::IsActive(registry, entity)) return entity;
    }
    return entt::null;
}

// The scene's MAIN camera: the primary one that clears colour of the highest CameraComponent::priority (of equal priorities, the first the view walks, as it always was),
// else a primary one that does not (so a view-model camera left primary, the default, is drawn over the world camera and not instead of it), falling back to the first camera
// whose clear mode is Colour and then to the first camera at all, so a scene authored before the flags existed still renders. The other cameras that draw over it are
// core/CameraViews.hpp's.
//
// "The first the view walks" (of equal priorities, and of the two fallbacks) is the pool's history, and the camera rigs and a script's camera calls act on the answer in
// the tick: with PhysicsSettings::canonicalOrder (HS18) the walk is by stable id, so the lowest id wins.
//
// ENABLED and ACTIVE cameras only: a camera that is switched off, or hangs under an entity that is, is not the scene's camera, and a
// scene whose only camera is off renders as a scene with no camera does (the callers fall back to the editor camera).
inline entt::entity FindPrimaryCamera(const entt::registry& registry) {
    entt::entity best = entt::null;    // the primary camera clearing colour of the highest priority; of equal ones, the first walked
    entt::entity over = entt::null;    // else the primary camera of the highest priority that draws over (DepthOnly or None)
    entt::entity plain = entt::null;   // else the first camera whose clear mode is Colour, so an overlay is not looked through while another can be
    entt::entity any = entt::null;     // else the first camera at all
    const bool anyInactive = Activation::Any(registry);
    for (auto entity : CanonicalOrder::Walk(registry, registry.view<const CameraComponent>(), CanonicalOrder::Physics(registry))) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const CameraComponent& camera = registry.get<CameraComponent>(entity);
        if (!camera.enabled || !camera.targetTexture.empty()) continue;   // HP3: a camera with a target draws into a picture, never the screen
        entt::entity& primary = camera.clearMode == CameraClearMode::Colour ? best : over;
        if (camera.isPrimary && (primary == entt::null || camera.priority > registry.get<CameraComponent>(primary).priority)) primary = entity;
        if (plain == entt::null && camera.clearMode == CameraClearMode::Colour) plain = entity;
        if (any == entt::null) any = entity;
    }
    if (best != entt::null) return best;
    if (over != entt::null) return over;
    return plain != entt::null ? plain : any;
}

// The light whose ambient colours light the scene.
//
// Ambient is a scene-wide term taken from one light, and which one used to be
// decided by EnTT's iteration order - which walks its packed array backwards,
// so it was the light created LAST. A scene's sun could carry a carefully
// authored sky colour and be ignored in favour of a point light's default,
// and adding any light changed the ambient of the whole scene.
//
// Hemispheric ambient stands in for the sky, so the sky light is the one that
// should supply it: the first shadow-casting directional light, then any
// directional light, then whatever exists at all so a scene of nothing but
// point lights is not black. That last case is order-dependent, deliberately:
// with no directional light there is no sky light to prefer and any lamp is as
// good an answer as another - what matters is that there IS one, or the scene
// goes black rather than merely differently lit.
//
// ACTIVE lights only, for the reason FindPrimaryCamera gives: a switched-off sun is not the sky.
inline entt::entity FindAmbientLight(entt::registry& registry) {
    entt::entity anyDirectional = entt::null;
    entt::entity anyLight = entt::null;

    const bool anyInactive = Activation::Any(registry);
    for (auto entity : registry.view<LightComponent>()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const auto& light = registry.get<LightComponent>(entity);
        const bool directional = light.type == static_cast<int>(LightType::Directional);

        if (directional && light.castsShadow) return entity;
        if (directional && anyDirectional == entt::null) anyDirectional = entity;
        if (anyLight == entt::null) anyLight = entity;
    }

    return anyDirectional != entt::null ? anyDirectional : anyLight;
}

} // namespace Supersonic
