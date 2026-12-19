#pragma once

#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "platform/Window.hpp"

namespace Supersonic {

// The viewport's own fly camera, owned by the editor rather than the scene.
//
// Before this there was only the scene's CameraComponent, so flying around in
// the editor permanently moved the game camera - and CameraSystem drove *every*
// camera entity in lockstep, which broke the moment a scene had two. Edit mode
// now flies this camera and leaves the scene untouched; play mode renders
// through the scene's active camera.
class EditorCamera {
public:
    // viewportHovered gates the *start* of a look, and holding the right button
    // is what enables both looking and the fly keys. Deliberately not ImGui's
    // WantCaptureMouse, which the viewport window sets unconditionally and which
    // therefore suppressed camera input across the entire viewport.
    void Update(Window& window, float deltaTime, bool viewportHovered);

    void SetAspect(float aspect) { m_camera.aspect = aspect; }

    // How tall the viewport is in PIXELS, which orthographic panning needs and
    // an aspect ratio cannot supply.
    //
    // A pan has to move the world by exactly as far as the cursor moved, or the
    // scene slides out from under the pointer and the drag feels like it is
    // fighting you. That conversion is orthoHeight world units over this many
    // pixels, so it needs the height itself and not the ratio of the two sides.
    void SetViewportHeight(float pixels) { m_viewportHeight = pixels > 1.0f ? pixels : 1.0f; }

    // Whether the viewport looks through a box rather than a pyramid.
    //
    // THE EDITOR COULD NOT SHOW AN ORTHOGRAPHIC VIEW AT ALL. CameraComponent has
    // had the projection, the ortho matrix, picking and serialisation since the
    // day a 2D game was contemplated - but nothing in src/editor/ ever wrote
    // `projection`, so the only way to look through one was to load a scene
    // whose camera already said so, and the only way to author that was to edit
    // the file by hand. A 2D scene could be built and could not be seen.
    void SetOrthographic(bool orthographic);
    bool IsOrthographic() const { return m_camera.isOrthographic(); }

    // How far the eye moves for a drag of dx, dy PIXELS.
    //
    // Static and pure because it is a SIGN, and a sign is the one thing here
    // that a screenshot cannot show and a person notices immediately: get it
    // backwards and the world runs away from the pointer instead of following
    // it. The rest of the 2D controls need GLFW and a window, which is exactly
    // the argument this class makes for splitting anything decidable out of
    // them - and having made that argument, the first version of this shipped
    // sixty lines that nothing had ever executed.
    static glm::vec3 PanOffset(float worldPerPixel, float dx, float dy,
                               const glm::vec3& right, const glm::vec3& up);

    // The vertical span after a wheel notch. Multiplicative, so it moves by the
    // same proportion of what you are looking at however far out you are, and
    // clamped at both ends because a multiplicative zoom has zero as a fixed
    // point it can never climb back out of.
    static float ZoomedHeight(float current, float scroll);

    const CameraComponent& Get() const { return m_camera; }

    // Frames a point, used by "focus on selection".
    void FocusOn(const glm::vec3& target, float distance = 5.0f);

    // ---- S23: navigation -------------------------------------------------------------------------------------------------
    //
    // The pure parts are static and tested in tests/test_camera.cpp; the members below call them with the camera's own state.
    // `Update` is where the mouse and keys reach them, and a real pointer is the one thing nothing here runs on the cloud box.

    // The six views down an axis. Front looks along -Z (the 2D view: the camera stands on +Z and X is to the right), Back along +Z,
    // Left along +X (the camera stands on -X), Right along -X, Top down -Y and Bottom up +Y.
    enum class AxisView { Front, Back, Left, Right, Top, Bottom };

    struct Angles {
        float yaw;
        float pitch;
    };

    // The yaw and pitch (degrees) of a view. Top and Bottom are 89.99 degrees, not 90: CameraComponent::updateCameraVectors builds the
    // right vector from front x worldUp, which is zero when front IS up, and it is not changed here.
    static Angles AxisAngles(AxisView view);

    // Whether a pose is (within 0.01 degree) one of the six, and which.
    static bool IsAxisView(float yawDegrees, float pitchDegrees);
    static bool IsAxisView(float yawDegrees, float pitchDegrees, AxisView& outWhich);

    struct Pose {
        glm::vec3 position;
        float yaw;
        float pitch;
    };

    // The camera after turning by (deltaYaw, deltaPitch) degrees about `pivot`, as the eye of a camera that keeps looking at it: the
    // pitch is held to +/-89.99 (so a Top or Bottom view, which are 89.99, can be orbited from without a jump), and the eye's offset from the pivot is carried through the rotation the camera ACTUALLY
    // made, so the pivot stays at the same place in view space (the same spot on the screen) even where the pitch stops. The signs are
    // the look's: a positive yaw turns the view to the right, a positive pitch up. A zero delta returns the pose it was given.
    static Pose Orbit(const glm::vec3& position, float yaw, float pitch, const glm::vec3& pivot, float deltaYaw, float deltaPitch);

    // The scale a dolly and a pan work at, in [0.05, 5000]: how far ahead of the eye the pivot is along the view axis; when it is not ahead (behind
    // the eye, abeam of it, or within 5 cm of it) its distance from the eye, and 10 when that is under 5 cm too; 10 for a pivot that is not a
    // number. (A pivot behind the eye used to be the 0.05 floor, which is a dolly that goes nowhere: it never stalls at zero and never runs away.)
    static float DollyDepth(const glm::vec3& eye, const glm::vec3& front, const glm::vec3& pivot);

    // How far to move along the view axis for `scroll` wheel notches at `depth` ahead: positive (forward) for a positive scroll. The
    // depth shrinks by 0.88 per notch like the orthographic zoom, so the same notch is the same proportion of what you are looking at,
    // and ends in [0.05, 5000].
    static float DollyOffset(float depth, float scroll);

    // World units one pixel is worth at `depth` ahead of a perspective eye: 2 tan(fov / 2) depth / viewportHeight. What a middle-button
    // pan multiplies by so the point under the pointer stays under it. (The orthographic equivalent is orthoHeight / viewportHeight.)
    static float WorldPerPixel(float fovDegrees, float depth, float viewportHeight);

    // The fly speed after wheel notches with the right button down: 1.2 per notch, clamped to [0.25, 200].
    static float FlySpeedAfterScroll(float current, float scroll);

    // Whether W, A, S, D pan the 2D view: only while the right button is down AND the drag latch is on, as the fly keys need it. They
    // used to pan with no button, so W panned the view up and set the gizmo to Translate in the same frame.
    static bool OrthoKeyPan(bool rightHeld, bool looking);

    // The distance at which a sphere of `radius` fits the (smaller of the) vertical and horizontal field of view.
    static float FramingDistance(float radius, float fovDegrees, float aspect);

    struct Framing {
        glm::vec3 position;
        float orthoHeight;
        float farPlane;
    };

    // The pose that fits a world box in the view, looking the way the camera already looks. Perspective: the eye backs off along the
    // view axis to FramingDistance of the box's bounding sphere (x 1.1), and the far plane is what holds the box.
    // Orthographic: the height is the box's extent along the view's own up and right axes (the wider of the two, at the aspect) x 1.1,
    // and the eye stands the same distance back. The far plane is what the box needs and never under the editor camera's own 100 metres, so
    // it follows the scene down as well as up. An empty or non-finite box, or one further than 1e7 metres from the origin on any axis
    // (the half diagonal of a box of +-2e19 overflows a float), returns the camera as it is.
    static Framing FrameBoundsFor(const CameraComponent& camera, const glm::vec3& boundsMin, const glm::vec3& boundsMax);

    void SetAxisView(AxisView view);                // keeps the distance to the pivot; looks at the pivot
    void OrbitBy(float dxPixels, float dyPixels);   // perspective only: a 2D view stays square
    void PanBy(float dxPixels, float dyPixels);     // both projections, at the pivot's depth
    void DollyBy(float scroll);                     // perspective: toward the pivot; orthographic: the zoom
    bool FrameBounds(const glm::vec3& boundsMin, const glm::vec3& boundsMax); // false (the camera untouched) for a box FrameBoundsFor cannot use

    // The point a view turns about and a dolly runs toward: the selection's centre when the editor hands one in (every frame, from the
    // selection), else the point `OrbitDistance()` ahead of the eye.
    void SetPivotHint(const glm::vec3& pivot) { m_pivotHint = pivot; m_hasPivotHint = true; }
    void ClearPivotHint() { m_hasPivotHint = false; }
    glm::vec3 Pivot() const;
    float OrbitDistance() const { return m_orbitDistance; }

    // True while the right button's look (the fly camera's, or the 2D view's pan) holds the pointer.
    bool IsLooking() const { return m_looking; }

    // The rule that starts the Alt + left-button orbit, with what it reads as arguments (the window is not needed to test it). It starts
    // on the frame the left button GOES DOWN with Alt already held (`leftPressedThisFrame`, from PressEdge), over the viewport, with
    // nothing else owning the pointer, in a perspective view. A test of "both are down" started it whenever Alt was touched during a
    // drag that had begun without it (a gizmo drag turned the camera as well) and when a drag from a panel arrived over the viewport.
    static bool OrbitStarts(bool altHeld, bool leftPressedThisFrame, bool viewportHovered, bool rightOwnsPointer, bool panning,
                            bool middleHeld, bool orthographic);

    // True on the frame `held` becomes true after being false; `wasHeld` is what the last call saw and is updated.
    static bool PressEdge(bool& wasHeld, bool held);

    float FlySpeed() const { return m_camera.movementSpeed; }
    void SetFlySpeed(float speed);

private:
    void updateOrthographic(struct GLFWwindow* native, float deltaTime,
                            bool viewportHovered, bool rightHeld);

    // The middle-button pan and the Alt + left-button orbit (card S23), latched like the look.
    void updateDrags(struct GLFWwindow* native, bool viewportHovered, bool rightHeld);

    CameraComponent m_camera = [] {
        CameraComponent c;
        c.fov = 50.0f;
        c.position = glm::vec3(0.6f, 2.6f, 9.5f);
        c.yaw = -92.0f;
        c.pitch = -12.0f;
        c.movementSpeed = 6.0f;
        c.updateCameraVectors();
        return c;
    }();

    bool m_looking{false};
    bool m_firstMouse{true};
    double m_lastX{0.0};
    double m_lastY{0.0};

    float m_viewportHeight{720.0f};

    // What the fly camera was framing when the view went flat, so switching
    // back returns to it rather than to wherever the pan left the eye. An
    // orthographic pan moves the eye a long way sideways and the depth it sits
    // at stops meaning anything, so restoring the position is the only way the
    // toggle is reversible.
    glm::vec3 m_perspectivePosition{0.6f, 2.6f, 9.5f};
    float m_perspectiveFov{50.0f};

    // S23: where the eye was LOOKING when the view went flat, with the position above, so the way back returns to the same view and
    // not to whatever square-on view the 2D one was.
    float m_perspectiveYaw{-92.0f};
    float m_perspectivePitch{-12.0f};

    glm::vec3 m_pivotHint{0.0f};
    bool m_hasPivotHint{false};

    // The pivot when nothing is selected: this far ahead of the eye. Kept up to date by a dolly, a focus and a frame.
    float m_orbitDistance{8.0f};

    // The orbit's own latch (Alt + left button), separate from the right button's look so the two never read each other's last cursor.
    bool m_orbiting{false};
    bool m_panning{false};
    bool m_leftWasHeld{false};   // for the orbit's press edge; only read in edit mode, where Update runs every frame
    double m_lastOrbitX{0.0};
    double m_lastOrbitY{0.0};
};

} // namespace Supersonic
