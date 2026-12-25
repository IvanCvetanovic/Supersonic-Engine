#include "editor/CameraRig3DInspector.hpp"

#include <algorithm>

#include "imgui.h"

#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/Easing.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {

namespace CameraRig3DInspector {

namespace {

constexpr float kLimit = 1.0e6f;

void tip(const char* text) {
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
}

// AlwaysClamp: a number typed into the field is held to the range too, so that it cannot be one the next snapshot writes as something else.
bool number(const char* label, float& value, float speed, float lo, float hi, const char* help) {
    const bool edited = ImGui::DragFloat(label, &value, speed, lo, hi, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    tip(help);
    return edited;
}

bool vector3(const char* label, glm::vec3& value, const char* help) {
    const bool edited = ImGui::DragFloat3(label, &value.x, 0.05f, -kLimit, kLimit, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    tip(help);
    return edited;
}

bool vector2(const char* label, glm::vec2& value, const char* help) {
    const bool edited = ImGui::DragFloat2(label, &value.x, 0.1f, -kLimit, kLimit, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    tip(help);
    return edited;
}

bool flag(const char* label, bool& value, const char* help) {
    const bool edited = ImGui::Checkbox(label, &value);
    tip(help);
    return edited;
}

bool whole(const char* label, uint32_t& value, uint32_t most, const char* help) {
    int typed = static_cast<int>(std::min(value, most));
    const bool edited = ImGui::InputInt(label, &typed);
    tip(help);
    if (edited) value = static_cast<uint32_t>(std::clamp(typed, 0, static_cast<int>(most)));
    return edited;
}

// An entity named by its stable id, and whether it names one.
bool reference(const entt::registry& registry, const char* label, EntityRef& value, const char* help) {
    EntityIds::Id typed = value.id;
    const bool edited = ImGui::InputScalar(label, ImGuiDataType_U64, &typed);
    tip(help);
    if (edited) value.id = std::min(typed, EntityIds::kMax);
    ImGui::SameLine();
    if (value.id == EntityIds::kNone) {
        ImGui::TextDisabled("none");
    } else if (value.Resolve(registry) != entt::null) {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "resolves");
    } else {
        ImGui::TextColored(ImVec4(0.90f, 0.30f, 0.30f, 1.0f), "no entity");
    }
    return edited;
}

} // namespace

bool Draw(entt::registry& registry, entt::entity entity) {
    auto* rig = registry.try_get<CameraRig3DComponent>(entity);
    if (rig == nullptr) return false;
    bool edited = false;

    static const char* const kModes[] = {"Follow", "Orbit", "RTS", "First Person", "Rail"};
    int mode = static_cast<int>(rig->mode);
    if (ImGui::Combo("Mode##camrig3d", &mode, kModes, kCameraRigModes)) {
        rig->mode = static_cast<CameraRigMode>(std::clamp(mode, 0, kCameraRigModes - 1));
        edited = true;
    }
    int priority = rig->priority;
    if (ImGui::InputInt("Priority##camrig3d", &priority)) {
        rig->priority = priority;
        edited = true;
    }
    tip("The active rig with the highest priority drives its camera; a tie goes to the lower entity id.");
    edited |= reference(registry, "Camera##camrig3d", rig->camera, "The camera it drives. None: the camera on this entity, else the primary camera.");
    edited |= reference(registry, "Target##camrig3d", rig->target, "What it looks at. None: this entity, unless that is the camera.");
    edited |= whole("Blend Ticks##camrig3d", rig->blendTicks, 1000000u, "How many game ticks it takes to take the camera over from another rig. 0 cuts.");
    int ease = static_cast<int>(std::min<uint32_t>(rig->blendEase, Easing::kCount - 1));
    if (ImGui::SliderInt("Blend Ease##camrig3d", &ease, 0, static_cast<int>(Easing::kCount) - 1, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        rig->blendEase = static_cast<uint32_t>(ease);
        edited = true;
    }
    tip("The easing curve of the blend (0 is linear).");

    const bool follow = rig->mode == CameraRigMode::Follow;
    const bool orbit = rig->mode == CameraRigMode::Orbit;
    const bool rts = rig->mode == CameraRigMode::Rts;
    const bool eye = rig->mode == CameraRigMode::FirstPerson;
    const bool rail = rig->mode == CameraRigMode::Rail;

    edited |= vector3("Look Offset##camrig3d", rig->lookOffset,
                      eye ? "The eye on the target, in its own heading frame." : "The point on the target the camera is about, above its origin.");
    if (follow) {
        edited |= vector3("Offset##camrig3d", rig->offset, "Where the camera stands from that point.");
        edited |= flag("Follow Yaw##camrig3d", rig->followYaw, "The offset turns with the target's heading (it faces its local +Z).");
    }
    if (follow || orbit || rail) edited |= number("Damping (s)##camrig3d", rig->damping, 0.01f, 0.0f, 60.0f, "The time constant of a critically damped spring. 0 is at once.");
    if (orbit || rts) {
        edited |= number("Yaw##camrig3d", rig->yaw, 0.5f, -360.0f, 360.0f, "Degrees; where the view starts.");
        edited |= number("Pitch##camrig3d", rig->pitch, 0.5f, -89.0f, 89.0f, "Degrees up; negative looks down.");
        edited |= number("Distance##camrig3d", rig->distance, 0.1f, 0.0f, kLimit, "How far back the camera starts.");
        edited |= number("Min Distance##camrig3d", rig->minDistance, 0.1f, 0.0f, kLimit, "The closest it zooms.");
        edited |= number("Max Distance##camrig3d", rig->maxDistance, 0.1f, 0.0f, kLimit, "The furthest it zooms.");
        edited |= number("Min Pitch##camrig3d", rig->minPitch, 0.5f, -89.0f, 89.0f, "The lowest the view tilts.");
        edited |= number("Max Pitch##camrig3d", rig->maxPitch, 0.5f, -89.0f, 89.0f, "The highest the view tilts.");
        edited |= flag("Reads Input##camrig3d", rig->readsInput, "LookX/LookY, the wheel, and the mouse with AltFire held (RTS: MoveX/MoveY too).");
        edited |= number("Turn Speed##camrig3d", rig->turnSpeed, 1.0f, 0.0f, 3600.0f, "Degrees a second at full LookX / LookY.");
        edited |= number("Mouse Sensitivity##camrig3d", rig->mouseSensitivity, 0.01f, 0.0f, 100.0f, "Degrees per pixel.");
        edited |= number("Zoom Step##camrig3d", rig->zoomStep, 0.1f, 0.0f, kLimit, "World units a wheel notch zooms.");
    }
    if (rts) {
        edited |= number("Pan Speed##camrig3d", rig->panSpeed, 0.1f, 0.0f, kLimit, "World units a second.");
        edited |= flag("Edge Pan##camrig3d", rig->edgePan, "The pointer at the edge of the game view pans.");
        edited |= number("Edge Margin (px)##camrig3d", rig->edgeMargin, 0.5f, 0.0f, 1000.0f, "How wide the edge is.");
        edited |= flag("Use Bounds##camrig3d", rig->useBounds, "Keeps the focus inside a rectangle on the ground.");
        if (rig->useBounds) {
            edited |= vector2("Bounds Min##camrig3d", rig->boundsMin, "World x and z.");
            edited |= vector2("Bounds Max##camrig3d", rig->boundsMax, "World x and z.");
        }
        edited |= flag("Confine Pointer##camrig3d", rig->confinePointer, "Asks for the pointer to stay in the window when this rig takes the camera over.");
    }
    if (eye) edited |= number("Pitch##camrig3d", rig->pitch, 0.5f, -89.0f, 89.0f, "Used only when no PlayerAim drives the camera.");
    if (rail) {
        edited |= reference(registry, "Rail##camrig3d", rig->rail, "An entity with a Spline.");
        edited |= flag("Tracks Target##camrig3d", rig->railTracksTarget, "At the point of the rail nearest the target; off, it advances at Rail Speed.");
        if (!rig->railTracksTarget) edited |= number("Rail Speed##camrig3d", rig->railSpeed, 0.1f, -kLimit, kLimit, "World units a second.");
    }
    edited |= number("Fov##camrig3d", rig->fov, 0.5f, 0.0f, 179.0f, "Degrees. 0 leaves the camera's own.");

    if (follow || orbit || rts) {
        edited |= flag("Collision##camrig3d", rig->collision, "Pulls the camera in so that the world does not come between it and its pivot.");
        if (rig->collision) {
            edited |= number("Collision Radius##camrig3d", rig->collisionRadius, 0.01f, 0.01f, 100.0f, "The sphere that is cast.");
            edited |= number("Recover Time (s)##camrig3d", rig->recoverTime, 0.01f, 0.0f, 60.0f, "Half of what is left every this many seconds, going back out.");
            uint32_t mask = rig->collisionMask;
            if (ImGui::InputScalar("Collision Mask##camrig3d", ImGuiDataType_U32, &mask)) {
                rig->collisionMask = mask;
                edited = true;
            }
            tip("The layers that are obstacles, a bit each.");
        }
    }

    edited |= number("Shake Max Offset##camrig3d", rig->shakeMaxOffset, 0.01f, 0.0f, 1000.0f, "The furthest a full shake moves the picture. Presentation only.");
    edited |= number("Trauma Decay (/s)##camrig3d", rig->traumaDecay, 0.01f, 0.0f, 1000.0f, "Trauma lost per second of tick time.");
    edited |= number("Shake Frequency (Hz)##camrig3d", rig->shakeFrequency, 0.1f, 0.01f, 1000.0f, "How fast the shake moves.");
    int seed = static_cast<int>(rig->shakeSeed);
    if (ImGui::InputInt("Shake Seed##camrig3d", &seed)) {
        rig->shakeSeed = static_cast<uint32_t>(seed);
        edited = true;
    }
    edited |= flag("Shake Affects Picking##camrig3d", rig->shakeAffectsPicking, "Off: a click goes through the steady view.");

    if (rig->state.live) {
        ImGui::TextDisabled("Driving the camera (trauma %.2f).", static_cast<double>(rig->state.trauma));
    } else {
        ImGui::TextDisabled("Not driving a camera (it starts on the first tick of Play, if it wins).");
    }
    return edited;
}

} // namespace CameraRig3DInspector

} // namespace Supersonic
