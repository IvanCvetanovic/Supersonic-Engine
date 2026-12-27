#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <entt/entt.hpp>

#include "core/FogExtras.hpp"
#include "core/MeshData.hpp"
#include "core/VisionSystem.hpp"

namespace Supersonic {

// What a player is shown of the vision store (core/VisionSystem.hpp): units hidden, a fog picture, and a mesh to lay it over the ground. Presentation: nothing here is
// hashed, and nothing changes what the simulation knows. A game calls these from its own frame, for the team its player looks as.

// Whether `entity` or an ancestor of it is a unit the last FogHider::Apply hid, for what draws or picks beside RenderableComponent::isVisible: decals on it and
// SelectionPick. False with no hider, and after its Restore.
bool FogHides(const entt::registry& registry, entt::entity entity);

// Hides what a team does not see by writing RenderableComponent::isVisible, the one flag the renderer and ray picking already read; FogHides answers the rest.
class FogHider {
public:
    // Every entity with a VisionComponent is shown when its team is `viewTeam` or `viewTeam` sees it, and hidden otherwise: the hider owns these entities' visibility, so a
    // save written while something was hidden is put right by the next call. Their descendants follow, and only what this hid comes back. An effect that belongs to a unit
    // (FogOwnerComponent, Effects::SetOwner) is hidden with it, under it too. With no store, or a view team the grid does not have (a spectator), everything this hid is shown
    // again and nothing is hidden.
    void Apply(entt::registry& registry, uint32_t viewTeam);

    // What the units it hides take with them besides (core/FogExtras.hpp), read by the next Apply. All off: nothing but what Apply itself hides.
    FogExtras extras;

    // Shows everything this hid and forgets it. Call it before a save is written: a hidden CHILD is saved as hidden, and no later hider knows that it was this that hid it.
    void Restore(entt::registry& registry);

    size_t HiddenCount() const { return m_hidden.size(); }

private:
    struct Hidden {
        entt::entity entity{entt::null};
        uint64_t key{0};   // so that an identifier given to another entity is not shown by mistake
    };
    std::vector<Hidden> m_hidden;   // in identifier order
};

// The colours of the three states of a cell, as red, green, blue, alpha.
struct FogColours {
    std::array<uint8_t, 4> unexplored{0, 0, 0, 255};
    std::array<uint8_t, 4> explored{0, 0, 0, 140};
    std::array<uint8_t, 4> visible{0, 0, 0, 0};
};

// An RGBA8 picture, row 0 first; row 0 is the grid's cell row 0.
struct FogImage {
    uint32_t width{0};
    uint32_t height{0};
    std::vector<uint8_t> rgba;
};

// One team's fog as a picture, for a minimap (UIImageStore::Update) or a ground overlay (TextureRegistry::ReplaceRGBA). `smooth` upsamples twice and blurs once (3 x 3), so
// that the edges are soft under a linear filter; otherwise one pixel a cell. False (and `out` empty) for a team the store does not have.
bool ComposeFog(const VisionState& state, uint32_t team, const FogColours& colours, bool smooth, FogImage& out);

// The grid as a mesh in world space that follows the ground layer, `lift` above it: a vertex at every cell corner (the highest ground of the cells that meet there), UVs that
// lie the ComposeFog picture over the grid. For MeshRegistry::Replace, drawn with a blended material whose albedo is the picture.
void BuildFogOverlayMesh(const VisionState& state, float lift, MeshData& out);

} // namespace Supersonic
