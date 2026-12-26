#include "core/StrategyCameraSystem.hpp"

#include <string>

#include "core/Accessibility.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/Input.hpp"
#include "core/TerrainPick.hpp"
#include "core/ViewportInfo.hpp"

namespace Supersonic {

namespace {

float axisOf(const std::string& name) { return name.empty() ? 0.0f : Input::GetAxis(name); }
bool heldAction(const std::string& name) { return !name.empty() && Input::IsDown(name); }

// The first call: look where the camera already looks, from where it is, so the picture does not jump (unless its pitch or distance are outside the limits).
void takeOver(entt::registry& registry, const CameraComponent& lens, StrategyCameraState& state, const StrategyCameraSettings& settings) {
    const glm::vec3 front = CameraRig3D::Forward(lens.yaw, lens.pitch);
    const auto ground = TerrainPick::GroundPoint(registry, Ray{lens.position, front}, settings.groundPlaneHeight);
    StrategyCamera::Place(state, settings, lens.position, lens.yaw, lens.pitch, ground ? ground->distance : state.distance);
    // Placed for the limits; now what it looks at, which with no ground ahead is straight down its view.
    StrategyCamera::Focus(state, settings, ground ? ground->point : lens.position + CameraRig3D::Forward(state.yaw, state.pitch) * state.distance, true);
}

} // namespace

StrategyCameraInput StrategyCameraSystem::ReadInput(entt::registry& registry, const CameraComponent& camera, StrategyCameraState& state,
                                                    const StrategyCameraSettings& settings) {
    StrategyCameraInput input;
    input.pan = {axisOf(settings.panXAxis), axisOf(settings.panYAxis)};
    input.turn = axisOf(settings.turnAxis);
    input.tilt = axisOf(settings.tiltAxis);
    input.zoomRate = axisOf(settings.zoomAxis);

    const auto* viewport = registry.ctx().find<ViewportInfo>();
    const CursorMode cursor = Input::EffectiveCursorMode();
    const bool focused = Input::WindowFocused();
    const bool locked = cursor == CursorMode::Locked;
    input.pointerConfined = cursor == CursorMode::Confined;
    if (viewport != nullptr) {
        input.viewSize = viewport->Size();
        input.pointer = viewport->ToLocal(Input::MousePosition());
        // The pointer is the game's and on its view (not on a panel, a HUD element or an on-screen control). A confined pointer is the game's wherever in the window it is.
        input.pointerInView = focused && !locked && !Input::PointerWithheld() && viewport->pointerOverGame &&
                              (input.pointerConfined || viewport->Contains(Input::MousePosition()));
    }
    if (input.pointerInView) input.notches = Input::Scroll();

    // ---- Turning with the mouse, from a press over the view (or with the pointer locked) until it is let go.
    const bool rotate = heldAction(settings.rotateAction);
    if (!rotate || !focused) state.rotating = false;
    else if (!state.rotateHeld && (input.pointerInView || locked)) state.rotating = true;
    state.rotateHeld = rotate;
    input.rotating = state.rotating;
    if (state.rotating) input.mouseDelta = Input::MouseDelta();

    // ---- Dragging the ground, from the frame after a press over the view: what was under the pointer stays under it.
    const bool drag = (settings.dragWithMiddleButton && Input::IsMouseButtonDown(MouseButton::Middle)) || heldAction(settings.dragAction);
    bool moving = false;
    if (!drag || !focused || locked) state.dragging = false;
    else if (!state.dragHeld && input.pointerInView) state.dragging = true;
    else moving = state.dragging;
    state.dragHeld = drag;
    if (moving) {
        const CameraComponent seen = StrategyCamera::Apply(camera, state, settings, false);
        const auto offset = StrategyCamera::DragOffset(seen, input.viewSize, input.pointer - Input::MouseDelta(), input.pointer, state.focus.y);
        if (offset) input.drag = *offset;
    }
    // The pointer at the edge does not scroll while it is turning or dragging.
    if (state.rotating || state.dragging) input.pointerInView = false;
    return input;
}

bool StrategyCameraSystem::Drive(entt::registry& registry, entt::entity camera, StrategyCameraState& state, const StrategyCameraSettings& settings, float dt) {
    if (camera == entt::null || !registry.valid(camera)) return false;
    auto* lens = registry.try_get<CameraComponent>(camera);
    if (lens == nullptr) return false;
    if (registry.any_of<InterpolatedCameraComponent, CameraFollowComponent>(camera) || CameraRig3DSystem::LiveRig(registry, camera) != entt::null) return false;

    if (!state.initialised) takeOver(registry, *lens, state, settings);
    if (lens->isOrthographic() && !(state.orthoDistance > 0.0f)) {
        state.orthoHeight = lens->orthoHeight;
        state.orthoDistance = state.distance;
    }
    StrategyCamera::Update(state, settings, ReadInput(registry, *lens, state, settings), dt);
    if (settings.followGround) {
        const auto ground = TerrainPick::HeightUnder(registry, state.focusGoal.x, state.focusGoal.z);
        StrategyCamera::FollowGround(state, settings, ground ? *ground : settings.groundPlaneHeight, dt);
    }
    // The shake is not drawn for a player who asked for less motion (HU10); its trauma still decays.
    *lens = StrategyCamera::Apply(*lens, state, settings, !Accessibility::ReduceMotion(registry));
    return true;
}

} // namespace Supersonic
