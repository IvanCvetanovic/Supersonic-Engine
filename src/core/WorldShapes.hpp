#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace Supersonic {

// Which of the buffer's two lists a shape goes to, and so which pipeline draws it.
//
// DepthTested is what the layer always was: lines against the scene's depth, so a ring on the ground goes behind the
// wall in front of it. Overlay is drawn with the depth test OFF (same shaders, same blend, a second pipeline), for the
// line that is wanted exactly where geometry would hide it: a collider's outline inside the opaque mesh it belongs to,
// or at equal depth to the surface it is the shape of. A blended 2D quad writes no depth, so a depth-tested line is not
// hidden by one; the overlay is for an opaque mesh or tile, and for a collider that coincides with its own surface.
enum class WorldShapePass : uint8_t { DepthTested, Overlay };

// Immediate-mode shapes drawn IN THE WORLD, against the scene's depth.
//
// The engine already had a shape layer, and it is a different thing: UICanvas
// draws into an ImGui list over the finished image, so its circles are screen
// circles, its sizes are authored units at a reference height, and nothing it
// draws can be occluded by geometry. Its own header says what it is for - "a 2D
// game with a fixed camera zoom" - and it is right for that.
//
// This is for the other case, and there are three differences that matter, each
// of which is a thing the UI layer cannot do rather than a thing it does badly:
//
//   * WORLD UNITS. A ring of radius 3 is three metres across at any camera
//     distance. The UI layer's sizes are fixed fractions of the screen, so a
//     ring drawn there stays the same size as the camera pulls back - which
//     reads as the ring growing.
//   * PERSPECTIVE. A circle on the ground is an ELLIPSE once the camera is
//     pitched over, and the amount depends on where it is on screen. A screen
//     circle is a circle wherever it is put.
//   * DEPTH. A decal on the ground goes BEHIND the wall in front of it. Drawing
//     over the finished image cannot express that at all, and the symptom is
//     range indicators and selection rings floating through terrain.
//
// IMMEDIATE, and cleared every frame. That is the shape a game's effect code
// already has - Bevy spells it Gizmos, and HUSK's whole combat FX layer is
// eighteen calls per frame with no retained state - and it means an effect that
// stops being emitted stops being drawn, with nothing to clean up. A retained
// component would make every transient ring somebody's bookkeeping problem.
//
// Everything is LINES. A filled shape needs a triangulation, a sort and an
// opinion about lighting; a line needs none of those and is what an indicator,
// a range ring, a path preview and a debug overlay are actually made of.
class WorldShapes {
public:
    struct Vertex {
        glm::vec3 position{0.0f};
        glm::vec4 color{1.0f};
    };

    // Every Add* takes a LAST parameter, the pass (above), defaulted to DepthTested so that a call written before the
    // overlay existed means what it always did.

    // Two vertices, appended. The unit of everything below.
    void AddLine(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color,
                 WorldShapePass pass = WorldShapePass::DepthTested);

    // A closed ring of `segments` line segments, in the plane whose normal is
    // `normal`. Defaults to the ground plane, because that is where nearly
    // every one of these goes.
    //
    // CLOSED, so the last segment returns to the first point - a ring drawn as
    // an open polyline has a visible notch, and at low segment counts it reads
    // as a rendering fault rather than as a missing segment.
    //
    // Segments are clamped to at least three: two would be a line drawn twice
    // and zero would be a silent nothing.
    void AddCircle(const glm::vec3& center, float radius, const glm::vec4& color,
                   int segments = 32, const glm::vec3& normal = glm::vec3(0.0f, 1.0f, 0.0f),
                   WorldShapePass pass = WorldShapePass::DepthTested);

    // An axis-aligned rectangle on the ground, from two opposite corners. What
    // a selection marquee projected into the world looks like, and what a
    // building footprint preview is.
    void AddGroundRect(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color,
                       WorldShapePass pass = WorldShapePass::DepthTested);

    // The twelve edges of an axis-aligned box. A bounds preview, and the thing
    // a debug overlay wants most often.
    void AddBox(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color,
                WorldShapePass pass = WorldShapePass::DepthTested);

    // ---- What a physics debug view needs (core/DebugDraw.hpp) ----
    //
    // Each is a pure function of its arguments, reserves the whole of its vertices before it writes one, and is dropped
    // whole when they do not fit, like every shape above.

    // Three great circles, one in each of the planes x, y and z through the centre: `segments` lines each (at least
    // three). A wireframe ball needs no more to read as one, and it is the same drawing whichever way the sphere is
    // turned.
    void AddSphere(const glm::vec3& center, float radius, const glm::vec4& color, int segments = 24,
                   WorldShapePass pass = WorldShapePass::DepthTested);

    // The shape of a capsule collider: the segment from a to b swept by `radius`. A ring at each end (perpendicular to
    // the axis), four lines along the sides from one ring to the other, and a half circle at each end in each of the two
    // planes that contain the axis. Every vertex is exactly `radius` from the segment. When a and b are the same point
    // it is a sphere, and is drawn as one.
    void AddCapsule(const glm::vec3& a, const glm::vec3& b, float radius, const glm::vec4& color, int segments = 24,
                    WorldShapePass pass = WorldShapePass::DepthTested);

    // A box that is not axis-aligned: the centre and the three HALF-EXTENT vectors, one per column (so a rotated and
    // scaled collider is its world matrix's columns times its half sizes). The corners are the centre plus or minus each
    // column, which keeps the rotation AND the scale; AddBox cannot say either.
    void AddOrientedBox(const glm::vec3& center, const glm::mat3& scaledAxes, const glm::vec4& color,
                        WorldShapePass pass = WorldShapePass::DepthTested);

    // An OPEN arc in the plane whose normal is `normal`, from `fromRad` to `toRad` measured from `startDir` (projected
    // into that plane) and turning right-handed about the normal, in `segments` lines (at least one). The first point is
    // exactly at fromRad and the last at toRad. What a hinge's limits are drawn with. A start direction along the normal
    // has no plane to be measured in, and one is chosen (as AddCircle's is) instead of drawing a NaN.
    void AddArc(const glm::vec3& center, float radius, const glm::vec3& normal, const glm::vec3& startDir,
                float fromRad, float toRad, const glm::vec4& color, int segments = 16,
                WorldShapePass pass = WorldShapePass::DepthTested);

    // A shaft from `from` to `to` and four barbs at the tip, `head` WORLD UNITS long (cut to half the arrow's length for
    // a short arrow) and opening 0.4 of it to the side. Five lines. An arrow with no length has no direction and adds
    // nothing, and does not count as a drop.
    void AddArrow(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color, float head = 0.15f,
                  WorldShapePass pass = WorldShapePass::DepthTested);

    // Three axis-aligned lines through `center`, each 2 x `half` long, in x, y, z order. A point that can be seen: an
    // anchor, a contact.
    void AddCross(const glm::vec3& center, float half, const glm::vec4& color,
                  WorldShapePass pass = WorldShapePass::DepthTested);

    // For a shape the caller draws as many AddLine calls (a hull, a heightfield): whether `lines` more lines fit under the ceiling,
    // both lists together. When they do not, they are counted in DroppedVertices() (two vertices a line) and false comes back,
    // and the caller draws none of it, which keeps the buffer's promise that a shape is whole or absent: the calls themselves
    // each check only their own two vertices, so a collider drawn line by line into a nearly full buffer was cut off part-way.
    // Holds nothing: the AddLine calls that follow each check the room again.
    bool ReserveLines(size_t lines) { return Reserve(lines * 2); }

    // The whole of `other`'s two lists after this one's, each list on its own and ALL OR NOTHING against the shared
    // ceiling: a bare vertex list no longer knows where one shape ends, so a list that does not fit is refused whole and
    // its vertex count added to DroppedVertices(). What `other` had already dropped is added too, so a buffer built from
    // an incomplete one says that it is. `other` is unchanged. Appending a buffer to itself does nothing.
    void Append(const WorldShapes& other);

    // Cleared by the renderer once it has consumed them, at the same point in
    // the frame every time. A caller that clears its own would race with
    // whatever else is drawing. A frame the renderer does NOT draw (the window
    // was resized, the swapchain was out of date, the surface was lost) clears
    // them too: they were emitted for that frame, and a second copy appended
    // by the next one would be drawn twice and could fill the ceiling.
    //
    // Both lists, and the drop count: DroppedVertices() is documented as "since the last Clear", and used to survive it.
    void Clear() {
        m_vertices.clear();
        m_overlay.clear();
        m_dropped = 0;
    }

    // The DEPTH-TESTED list: what the buffer held before there was an overlay, so every reader of it is unchanged.
    const std::vector<Vertex>& Vertices() const { return m_vertices; }

    // The overlay list (WorldShapePass::Overlay): drawn after the depth-tested one with the depth test off.
    const std::vector<Vertex>& OverlayVertices() const { return m_overlay; }

    // Both lists, which is what "is there anything to draw" and "how many" mean.
    bool Empty() const { return m_vertices.empty() && m_overlay.empty(); }

    // Lines, not vertices - the number a caller thinks in. Both lists.
    size_t LineCount() const { return (m_vertices.size() + m_overlay.size()) / 2; }

    // A ceiling, because an immediate-mode API invites a loop that forgot its
    // bound. Past this, further shapes are DROPPED rather than growing the
    // buffer without limit: a frame that tries to draw a million rings is a bug
    // in the caller, and the useful failure is a visibly truncated overlay at a
    // steady frame rate rather than an allocation spike nobody attributes.
    //
    // ONE ceiling over both lists together, so the one vertex buffer the renderer allocates (sized for this) always holds
    // the depth-tested list and the overlay list after it.
    static constexpr size_t kMaxVertices = 1u << 18;   // 262,144 - 131,072 lines

    // How many vertices were refused since the last Clear. Non-zero means the
    // overlay on screen is incomplete, and it is worth a caller being able to
    // say so rather than wondering.
    size_t DroppedVertices() const { return m_dropped; }

private:
    // Whether `additional` more vertices fit under the ceiling counting BOTH lists; when not, they are counted as dropped.
    bool Reserve(size_t additional);

    std::vector<Vertex>& listFor(WorldShapePass pass) {
        return pass == WorldShapePass::Overlay ? m_overlay : m_vertices;
    }

    // Writers that have already reserved: no check, no count.
    void pushLine(std::vector<Vertex>& list, const glm::vec3& from, const glm::vec3& to, const glm::vec4& color);
    void pushRing(std::vector<Vertex>& list, const glm::vec3& center, float radius, const glm::vec4& color,
                  int segments, const glm::vec3& normal);

    std::vector<Vertex> m_vertices;
    std::vector<Vertex> m_overlay;
    size_t m_dropped{0};
};

} // namespace Supersonic
