#include "editor/CameraRigInspector.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "imgui.h"

#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {

namespace CameraRigInspector {

namespace {

using Model = CameraFollowComponent::Model;
using LookAheadSource = CameraFollowComponent::LookAhead;
using Fit = CameraFollowComponent::Fit;

const ImVec4 kWarn(1.0f, 0.6f, 0.2f, 1.0f);

void tip(const char* text) {
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
}

// AlwaysClamp: a number TYPED into the field (a double click) is held to the range too, which the limits alone do not do, so that a typed
// 1e40 cannot be a value the next snapshot writes as something else.
bool dragFloat(const char* label, float& value, float speed, float lo, float hi, const char* help, const char* format = "%.3f") {
    const bool edited = ImGui::DragFloat(label, &value, speed, lo, hi, format, ImGuiSliderFlags_AlwaysClamp);
    tip(help);
    return edited;
}

bool dragFloat2(const char* label, glm::vec2& value, float speed, float lo, float hi, const char* help) {
    const bool edited = ImGui::DragFloat2(label, &value.x, speed, lo, hi, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    tip(help);
    return edited;
}

bool checkbox(const char* label, bool& value, const char* help) {
    const bool edited = ImGui::Checkbox(label, &value);
    tip(help);
    return edited;
}

// An enum of a byte as a combo. The value is written only when the person chose another.
template <class Enum>
bool combo(const char* label, Enum& value, const char* const* names, int count, const char* help) {
    int index = static_cast<int>(value);
    const bool edited = ImGui::Combo(label, &index, names, count);
    tip(help);
    if (edited) value = static_cast<Enum>(std::clamp(index, 0, count - 1));
    return edited;
}

// What the entity is called in a list: its tag, or "Entity", and its id.
std::string nameOf(const entt::registry& registry, entt::entity entity) {
    const auto* tag = registry.try_get<TagComponent>(entity);
    return (tag != nullptr && !tag->tag.empty() ? tag->tag : std::string("Entity")) + " (" + std::to_string(EntityIds::Of(registry, entity)) + ")";
}

// The target: chosen from what the scene has (an id is a name and not a quantity, and nothing an author would guess), and typed
// for what the list does not show. Entities with no id are not offered: a rig names its target by id, and an entity without one has
// none to name (EntityIds::Attach is on in the editor, which gives every entity of a scene one).
bool targetField(entt::registry& registry, entt::entity self, EntityRef& target) {
    bool edited = false;
    const entt::entity resolved = target.Resolve(registry);
    std::string preview = "none";
    if (target.id != EntityIds::kNone) preview = resolved != entt::null ? nameOf(registry, resolved) : "no entity (" + std::to_string(target.id) + ")";

    if (ImGui::BeginCombo("Target##camfollow", preview.c_str())) {
        if (ImGui::Selectable("none##camfollow", target.id == EntityIds::kNone)) {
            target.id = EntityIds::kNone;
            edited = true;
        }
        constexpr int kMaxListed = 1000;
        int listed = 0;
        for (const entt::entity other : registry.view<IdComponent, TransformComponent>()) {
            if (other == self) continue;   // a camera that follows itself has nothing to follow
            if (++listed > kMaxListed) {
                ImGui::TextDisabled("More entities than are listed: type the id below.");
                break;
            }
            const EntityIds::Id id = EntityIds::Of(registry, other);
            if (id == EntityIds::kNone) continue;
            const std::string label = nameOf(registry, other) + "##camfollowtarget" + std::to_string(id);
            if (ImGui::Selectable(label.c_str(), id == target.id)) {
                target.id = id;
                edited = true;
            }
        }
        ImGui::EndCombo();
    }
    tip("The entity the camera follows, by its stable id, so it survives a save, undo and Play/Stop.\n"
        "Empty: the rig leaves the camera where it is. An id that names nothing HOLDS the camera.");

    EntityIds::Id typed = target.id;
    if (ImGui::InputScalar("Target Id##camfollow", ImGuiDataType_U64, &typed)) {
        target.id = std::min(typed, EntityIds::kMax);   // held to what an id can be, so the next snapshot writes what was typed
        edited = true;
    }
    ImGui::SameLine();
    if (target.id == EntityIds::kNone) {
        ImGui::TextDisabled("none");
    } else if (resolved != entt::null) {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "resolves");
    } else {
        ImGui::TextColored(ImVec4(0.90f, 0.30f, 0.30f, 1.0f), "no entity");
    }
    return edited;
}

} // namespace

bool DrawFollow(entt::registry& registry, entt::entity entity) {
    auto* rig = registry.try_get<CameraFollowComponent>(entity);
    if (rig == nullptr) return false;
    bool edited = false;

    const auto* camera = registry.try_get<CameraComponent>(entity);
    if (camera == nullptr) {
        ImGui::TextColored(kWarn, "No Camera on this entity, so there is nothing for the rig to move.");
    } else if (camera->projection != CameraComponent::Projection::Orthographic) {
        ImGui::TextColored(kWarn, "The rig is for an orthographic camera: it moves X and Y and the zoom is the view's height.");
    }

    edited |= targetField(registry, entity, rig->target);
    edited |= dragFloat2("Offset##camfollow", rig->offset, 0.05f, -100000.0f, 100000.0f, "Added to the target's world position: where in the picture the target sits.");

    static const char* const kModels[] = {"Instant", "Lag", "Damped"};
    edited |= combo("Model##camfollow", rig->model, kModels, 3,
                    "Instant: the camera is on its goal every tick.\n"
                    "Lag: covers half of what is left every Smooth Time seconds.\n"
                    "Damped: a critically damped spring; Smooth Time is its time constant. Never overshoots from rest.");
    edited |= dragFloat("Smooth Time (s)##camfollow", rig->smoothTime, 0.01f, 0.0f, 60.0f, "Seconds. 0 is Instant whatever the model.");
    edited |= dragFloat2("Dead Zone (half)##camfollow", rig->deadZone, 0.05f, 0.0f, 100000.0f,
                         "The box about the camera inside which the target can move without the camera following (half extents, world units).");

    static const char* const kLookAhead[] = {"None", "Velocity", "Facing"};
    edited |= combo("Look Ahead##camfollow", rig->lookAheadSource, kLookAhead, 3,
                    "Velocity: looks ahead of the target's measured velocity.\nFacing: looks the way the target faces (the sign of its scale X).");
    if (rig->lookAheadSource != LookAheadSource::None) {
        edited |= dragFloat("Look Distance##camfollow", rig->lookAheadDistance, 0.05f, 0.0f, 1000.0f, "The furthest the look-ahead gets, in world units. 0 turns it off.");
        if (rig->lookAheadSource == LookAheadSource::Velocity) {
            edited |= dragFloat("Look Time (s)##camfollow", rig->lookAheadTime, 0.01f, 0.0f, 60.0f, "How many seconds of the target's velocity it looks ahead.");
        }
        edited |= dragFloat("Look Half-Life (s)##camfollow", rig->lookAheadHalfLife, 0.01f, 0.0f, 60.0f, "The look-ahead's own smoothing: half of what is left every this many seconds.");
    }

    edited |= dragFloat("Zoom Target##camfollow", rig->zoomTarget, 0.05f, 0.0f, 100000.0f,
                        "The orthographic height the zoom heads for. 0 leaves the camera's own Ortho Height alone.");
    edited |= dragFloat("Zoom Smooth Time (s)##camfollow", rig->zoomSmoothTime, 0.01f, 0.0f, 60.0f, "Seconds; the zoom is a damped spring of this time constant.");
    edited |= dragFloat("Min Ortho Height##camfollow", rig->minOrthoHeight, 0.05f, 0.0f, 100000.0f, "The smallest view height the zoom may reach. 0: no limit.");
    edited |= dragFloat("Max Ortho Height##camfollow", rig->maxOrthoHeight, 0.05f, 0.0f, 100000.0f, "The largest view height the zoom may reach. 0: no limit.");

    edited |= checkbox("Use Bounds##camfollow", rig->useBounds,
                       "Keeps the VIEW (not only its centre) inside a rectangle. The viewport's shape is read when the tick runs, so a different window\n"
                       "keeps the same view inside the same walls. A rectangle smaller than the view centres the view on it.");
    if (rig->useBounds) {
        edited |= dragFloat2("Bounds Min##camfollow", rig->boundsMin, 0.1f, -1000000.0f, 1000000.0f, "The lower left of the rectangle, in world units.");
        edited |= dragFloat2("Bounds Max##camfollow", rig->boundsMax, 0.1f, -1000000.0f, 1000000.0f, "The upper right of the rectangle, in world units.");
    }

    edited |= dragFloat("Shake Max Offset##camfollow", rig->shakeMaxOffset, 0.01f, 0.0f, 1000.0f, "The furthest a full shake (trauma 1) moves the picture, in world units. Presentation only.");
    edited |= dragFloat("Trauma Decay (/s)##camfollow", rig->traumaDecay, 0.01f, 0.0f, 1000.0f, "Trauma lost per second of tick time.");
    edited |= dragFloat("Shake Frequency (Hz)##camfollow", rig->shakeFrequency, 0.1f, 0.01f, 1000.0f, "How fast the shake moves.");
    int seed = static_cast<int>(rig->shakeSeed);
    if (ImGui::InputInt("Shake Seed##camfollow", &seed)) {
        rig->shakeSeed = static_cast<uint32_t>(seed);
        edited = true;
    }
    tip("Chooses the shake's pattern: two cameras with other seeds shake differently.");
    edited |= checkbox("Shake Affects Picking##camfollow", rig->shakeAffectsPicking,
                       "Off: a click goes through the steady view, so a shake never moves what a pointer hits. On: through the shaken one.");

    static const char* const kFits[] = {"None", "Integer", "Contain"};
    edited |= combo("Fit##camfollow", rig->fit, kFits, 3,
                    "None: the camera's own Ortho Height.\n"
                    "Integer: the largest whole number of screen pixels per design pixel that fits, so pixel art is never resampled unevenly.\n"
                    "Contain: the smallest view that shows the whole design area.");
    if (rig->fit != Fit::None) {
        edited |= dragFloat2("Design Size (px)##camfollow", rig->designSize, 1.0f, 1.0f, 100000.0f, "The picture the game is made at, in pixels.");
        edited |= dragFloat("Pixels Per Unit##camfollow", rig->pixelsPerUnit, 0.1f, 0.01f, 100000.0f, "How many design pixels are one world unit.");
    }
    edited |= checkbox("Pixel Snap##camfollow", rig->pixelSnap, "Rounds the DRAWN camera to a whole screen pixel (orthographic only). Nothing the simulation reads is rounded.");

    if (rig->initialised) {
        ImGui::TextDisabled("Rig state: position (%.2f, %.2f), zoom %.2f, trauma %.2f", rig->position.x, rig->position.y, rig->zoom, rig->trauma);
    } else {
        ImGui::TextDisabled("Rig state: not started (it starts on the first tick of Play).");
    }
    return edited;
}

bool AddFollow(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity) || registry.all_of<CameraFollowComponent>(entity)) return false;
    if (!registry.all_of<CameraComponent>(entity)) {
        // A second camera must not silently steal the primary flag from the one the scene is already using (the Camera menu's rule).
        bool anotherIsPrimary = false;
        for (const entt::entity other : registry.view<CameraComponent>()) {
            if (registry.get<CameraComponent>(other).isPrimary) {
                anotherIsPrimary = true;
                break;
            }
        }
        auto& camera = registry.emplace<CameraComponent>(entity);
        camera.projection = CameraComponent::Projection::Orthographic;
        camera.isPrimary = !anotherIsPrimary;
    }
    registry.emplace<CameraFollowComponent>(entity);
    return true;
}

bool DrawParallax(entt::registry& registry, entt::entity entity) {
    auto* layer = registry.try_get<ParallaxComponent>(entity);
    if (layer == nullptr) return false;
    bool edited = false;
    edited |= dragFloat2("Factor##parallax", layer->factor, 0.01f, -16.0f, 16.0f,
                         "How much of the camera's movement this layer follows, per axis: 1 is the world, 0 is glued to the screen, 0.5 is half the\n"
                         "camera's speed, above 1 is a foreground that moves faster. The entity and everything under it are shifted.");
    edited |= dragFloat2("Anchor##parallax", layer->anchor, 0.05f, -1000000.0f, 1000000.0f, "The camera position at which the layer appears exactly where it was placed.");
    ImGui::TextDisabled("Drawn shifted in Play; the editor view and the simulation never see the shift.");
    return edited;
}

} // namespace CameraRigInspector

} // namespace Supersonic
