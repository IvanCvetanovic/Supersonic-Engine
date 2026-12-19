#include "editor/EditorCamera.hpp"

#include "core/Input.hpp"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>

#include <glm/gtc/constants.hpp>

namespace Supersonic {

namespace {

// How far the 2D view may be zoomed, in world units of vertical span.
//
// Bounded at both ends rather than left open: the zoom is multiplicative, so
// without a floor it converges on zero and the world-per-pixel conversion below
// it becomes a division that produces nothing, and without a ceiling a few
// seconds of scrolling puts the far plane inside the view.
constexpr float kMinOrthoHeight = 0.05f;
constexpr float kMaxOrthoHeight = 5000.0f;

// S23. The dolly's depth, in world units ahead of the eye, is held to the same range as the orthographic zoom's height, for the same reason
// (a multiplicative step has zero for a fixed point it can never leave, and no ceiling runs the far plane into the view).
constexpr float kMinDollyDepth = 0.05f;
constexpr float kMaxDollyDepth = 5000.0f;
constexpr float kDollyPerNotch = 0.88f;
constexpr float kDollyDepthWhenUnknown = 10.0f;

// The fly speed's range and its step per wheel notch (right button held).
constexpr float kMinFlySpeed = 0.25f;
constexpr float kMaxFlySpeed = 200.0f;
constexpr float kFlySpeedPerNotch = 1.2f;

// An orbit's pitch stops one hundredth of a degree short of the pole: CameraComponent::updateCameraVectors builds the right vector from
// front x worldUp, which is zero at exactly 90. The six axis views' Top and Bottom sit at this same angle.
constexpr float kPolePitch = 89.99f;

// How far a view of a whole box stands off, and how much of the view the box may fill (a tenth is left round it).
constexpr float kFramingMargin = 1.1f;
constexpr float kFarPlaneMargin = 1.25f;

// The editor camera's own far plane, and the one a frame of a small scene brings it back to: CameraComponent's default, which is what the editor
// camera starts with. Nothing else writes it (the inspector's far field is the scene cameras'), so a frame that only ever grew it left one stray
// entity's distance in the cluster slices and the shadow far for good.
constexpr float kBaseFarPlane = 100.0f;

// How far from the origin a box can be and still be framed. Past it the half diagonal of a box of +-2e19 overflows a float (the eye and the far
// plane went infinite and the projection NaN), and a metre is below the spacing of the floats anyway.
constexpr float kMaxFrameCoordinate = 1.0e7f;

bool isFinite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// A box a camera can be framed on: finite, not inverted (a box of no size is allowed, it is a point) and no further out than a float can frame.
bool usableBox(const glm::vec3& lo, const glm::vec3& hi) {
    if (!isFinite3(lo) || !isFinite3(hi) || lo.x > hi.x || lo.y > hi.y || lo.z > hi.z) return false;
    const auto inRange = [](const glm::vec3& v) {
        return std::fabs(v.x) <= kMaxFrameCoordinate && std::fabs(v.y) <= kMaxFrameCoordinate && std::fabs(v.z) <= kMaxFrameCoordinate;
    };
    return inRange(lo) && inRange(hi);
}

// The camera's own vectors for an orientation, through the one function that makes them.
CameraComponent basisFor(float yaw, float pitch) {
    CameraComponent camera;
    camera.yaw = yaw;
    camera.pitch = pitch;
    camera.updateCameraVectors();
    return camera;
}

// A yaw as an angle in (-180, 180].
float wrapDegrees(float degrees) {
    float wrapped = std::fmod(degrees, 360.0f);
    if (wrapped > 180.0f) wrapped -= 360.0f;
    if (wrapped <= -180.0f) wrapped += 360.0f;
    return wrapped;
}

} // namespace

glm::vec3 EditorCamera::PanOffset(float worldPerPixel, float dx, float dy,
                                  const glm::vec3& right, const glm::vec3& up) {
    // THE EYE MOVES AGAINST THE DRAG, so the world moves with it and whatever
    // is under the pointer stays under it. Dragging the cursor right carries
    // the scene right, which means the camera goes left.
    //
    // And PLUS up for a positive dy, because screen Y grows DOWN: dragging
    // down is a negative move in view space, so the eye rising is what carries
    // the scene down with the hand.
    return -right * (dx * worldPerPixel) + up * (dy * worldPerPixel);
}

float EditorCamera::ZoomedHeight(float current, float scroll) {
    if (scroll == 0.0f) return std::clamp(current, kMinOrthoHeight, kMaxOrthoHeight);

    // Under one, so scrolling UP - a positive notch, the direction every tool
    // means by "zoom in" - SHRINKS the span and the world gets bigger.
    return std::clamp(current * std::pow(0.88f, scroll), kMinOrthoHeight, kMaxOrthoHeight);
}

void EditorCamera::SetOrthographic(bool orthographic) {
    if (orthographic == m_camera.isOrthographic()) return;

    if (orthographic) {
        m_perspectivePosition = m_camera.position;
        m_perspectiveFov = m_camera.fov;
        m_perspectiveYaw = m_camera.yaw;
        m_perspectivePitch = m_camera.pitch;
        m_camera.projection = CameraComponent::Projection::Orthographic;

        // SQUARE TO THE PLANE, unless the author already chose a view down an axis. The editor camera starts tilted (yaw -92, pitch
        // -12), and a "2D" view that is a few degrees off square puts every placement subtly out of true; the toggle never touched yaw
        // or pitch, so it showed exactly that. An axis view the author pressed Numpad 7 for is kept: it is what they asked to look at.
        if (!IsAxisView(m_camera.yaw, m_camera.pitch)) {
            const Angles front = AxisAngles(AxisView::Front);
            m_camera.yaw = front.yaw;
            m_camera.pitch = front.pitch;
        }

        // Framed to show roughly what the perspective view was showing at the
        // distance the eye was standing off the origin, so the toggle does not
        // throw away where you were looking. Half the vertical span of a
        // frustum at that distance IS tan(fov/2) * distance, which is the same
        // arithmetic ClusterGrid::ViewVolume is built out of.
        const float distance = std::max(glm::length(m_camera.position), 1.0f);
        m_camera.orthoHeight =
            std::clamp(2.0f * std::tan(glm::radians(m_camera.fov) * 0.5f) * distance,
                       kMinOrthoHeight, kMaxOrthoHeight);
    } else {
        m_camera.projection = CameraComponent::Projection::Perspective;
        m_camera.position = m_perspectivePosition;
        m_camera.fov = m_perspectiveFov;
        m_camera.yaw = m_perspectiveYaw;
        m_camera.pitch = m_perspectivePitch;
    }
    m_camera.updateCameraVectors();
}

void EditorCamera::Update(Window& window, float deltaTime, bool viewportHovered) {
#if !SUPERSONIC_WINDOW_GLFW
    // The fly camera reads the mouse and keys through GLFW. A borrowed window
    // (WindowBackend.hpp) only ever runs a game, which is never in edit mode
    // and so never flies it.
    (void)window;
    (void)deltaTime;
    (void)viewportHovered;
#else
    GLFWwindow* native = window.GetNativeWindow();

    const bool rightHeld = glfwGetMouseButton(native, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;

    // The middle-button pan and the Alt + left-button orbit (card S23), in both projections (the orbit starts only in perspective). Before
    // the right button's own look so that a drag that began with one never reads the other's last cursor.
    updateDrags(native, viewportHovered, rightHeld);

    if (m_camera.isOrthographic()) {
        updateOrthographic(native, deltaTime, viewportHovered, rightHeld);
        return;
    }

    // Latched, not sampled per frame: a look starts only over the viewport, but
    // once it has started the drag continues even as the cursor travels off the
    // panel - which it always does, because turning is a long sweep.
    if (!m_looking) {
        if (rightHeld && viewportHovered) {
            m_looking = true;
            m_firstMouse = true;
        }
    } else if (!rightHeld) {
        m_looking = false;
    }

    // The wheel (card S23): with the right button down it is the fly speed (the idiom of every fly camera: the keys are what moves, the
    // wheel is how fast), otherwise over the viewport it dollies toward the pivot, and a drag in progress (a pan, an orbit) is not
    // interrupted by it. The latch is the right button's, so a look that has left the panel still reads it.
    if (const float scroll = Input::Scroll(); scroll != 0.0f) {
        if (m_looking) {
            SetFlySpeed(FlySpeedAfterScroll(m_camera.movementSpeed, scroll));
        } else if (viewportHovered && !m_panning && !m_orbiting) {
            DollyBy(scroll);
        }
    }

    // Fly keys require the right button held - the WASD-with-right-mouse idiom.
    //
    // Not merely "the viewport has focus": E and Q would then collide with the
    // E and R gizmo-mode hotkeys, so flying up silently turned the translate
    // gizmo into a rotate ring, and holding W to fly forward re-forced translate
    // every frame. Requiring the button resolves it outright, because the gizmo
    // hotkeys are already suppressed while the right button is down.
    if (m_looking) {
        float speed = m_camera.movementSpeed * deltaTime;
        // Shift is the usual "move faster" modifier in an editor viewport.
        if (glfwGetKey(native, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) speed *= 3.0f;

        if (glfwGetKey(native, GLFW_KEY_W) == GLFW_PRESS) m_camera.position += m_camera.front * speed;
        if (glfwGetKey(native, GLFW_KEY_S) == GLFW_PRESS) m_camera.position -= m_camera.front * speed;
        if (glfwGetKey(native, GLFW_KEY_A) == GLFW_PRESS) m_camera.position -= m_camera.right * speed;
        if (glfwGetKey(native, GLFW_KEY_D) == GLFW_PRESS) m_camera.position += m_camera.right * speed;
        if (glfwGetKey(native, GLFW_KEY_E) == GLFW_PRESS) m_camera.position += m_camera.worldUp * speed;
        if (glfwGetKey(native, GLFW_KEY_Q) == GLFW_PRESS) m_camera.position -= m_camera.worldUp * speed;
    }

    if (!m_looking) return;

    double x = 0.0, y = 0.0;
    glfwGetCursorPos(native, &x, &y);

    if (m_firstMouse) {
        m_lastX = x;
        m_lastY = y;
        m_firstMouse = false;
    }

    const float dx = static_cast<float>(x - m_lastX) * m_camera.mouseSensitivity;
    const float dy = static_cast<float>(m_lastY - y) * m_camera.mouseSensitivity; // screen Y grows down
    m_lastX = x;
    m_lastY = y;

    m_camera.yaw += dx;
    m_camera.pitch = std::clamp(m_camera.pitch + dy, -89.0f, 89.0f);
    m_camera.updateCameraVectors();
#endif
}

// The 2D controls, which are not the 3D ones with the projection swapped.
//
// PANNING RATHER THAN FLYING, and the reason is not taste. Under an
// orthographic projection, moving along the view direction changes nothing you
// can see - the cross-section is the same rectangle at every depth, so W and S
// would be two keys that appear broken while quietly walking the eye towards
// the near plane until geometry starts vanishing into it. So the four keys pan
// in the view plane, where they do something.
//
// LOOKING IS OFF for the same kind of reason: a 2D view is authored square to
// its plane, and a right-drag that rolled it a few degrees would put every
// subsequent placement subtly out of true with no obvious way back. The drag is
// spent on the pan instead, which is what the button is for in every 2D editor.
//
// Zoom is the scroll wheel, multiplicative. Adding a constant would crawl when
// zoomed out and jump when zoomed in; a ratio moves by the same proportion of
// what you are looking at either way.
void EditorCamera::updateOrthographic(GLFWwindow* native, float deltaTime,
                                      bool viewportHovered, bool rightHeld) {
#if !SUPERSONIC_WINDOW_GLFW
    // Update() never calls this without GLFW; see there.
    (void)native;
    (void)deltaTime;
    (void)viewportHovered;
    (void)rightHeld;
#else
    if (viewportHovered) {
        m_camera.orthoHeight = ZoomedHeight(m_camera.orthoHeight, Input::Scroll());
    }

    // World units per pixel of cursor travel. This is what makes a drag stick
    // to the thing under the pointer.
    const float worldPerPixel = m_camera.orthoHeight / m_viewportHeight;

    // Latched exactly as the fly camera's look is, and for the same reason: a
    // pan starts over the viewport and then leaves it, because a pan is a long
    // sweep.
    if (!m_looking) {
        if (rightHeld && viewportHovered) {
            m_looking = true;
            m_firstMouse = true;
        }
    } else if (!rightHeld) {
        m_looking = false;
    }

    if (m_looking) {
        double x = 0.0, y = 0.0;
        glfwGetCursorPos(native, &x, &y);
        if (m_firstMouse) {
            m_lastX = x;
            m_lastY = y;
            m_firstMouse = false;
        }

        const float dx = static_cast<float>(x - m_lastX);
        const float dy = static_cast<float>(y - m_lastY);   // screen Y grows down
        m_lastX = x;
        m_lastY = y;

        m_camera.position += PanOffset(worldPerPixel, dx, dy, m_camera.right, m_camera.up);
    }

    // Keys pan too, and like the fly camera's they need the right button held (OrthoKeyPan). They did not, and W then panned the view up and
    // set the gizmo to Translate in the same frame, since the hotkeys only stand down while the right button is down; the middle button
    // and the wheel are the no-key ways to move a 2D view, and the gizmo hotkeys are the keys' when nothing is held.
    //
    // Speed scales with the zoom, so one key press crosses the same fraction of
    // the screen however far out you are - the same argument the multiplicative
    // zoom rests on.
    if (OrthoKeyPan(rightHeld, m_looking)) {
        float speed = m_camera.orthoHeight * 0.6f * deltaTime;
        if (glfwGetKey(native, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) speed *= 3.0f;

        if (glfwGetKey(native, GLFW_KEY_W) == GLFW_PRESS) m_camera.position += m_camera.up * speed;
        if (glfwGetKey(native, GLFW_KEY_S) == GLFW_PRESS) m_camera.position -= m_camera.up * speed;
        if (glfwGetKey(native, GLFW_KEY_A) == GLFW_PRESS) m_camera.position -= m_camera.right * speed;
        if (glfwGetKey(native, GLFW_KEY_D) == GLFW_PRESS) m_camera.position += m_camera.right * speed;
    }
#endif
}

bool EditorCamera::OrbitStarts(bool altHeld, bool leftPressedThisFrame, bool viewportHovered, bool rightOwnsPointer, bool panning,
                               bool middleHeld, bool orthographic) {
    return altHeld && leftPressedThisFrame && viewportHovered && !rightOwnsPointer && !panning && !middleHeld && !orthographic;
}

bool EditorCamera::PressEdge(bool& wasHeld, bool held) {
    const bool pressed = held && !wasHeld;
    wasHeld = held;
    return pressed;
}

void EditorCamera::updateDrags(GLFWwindow* native, bool viewportHovered, bool rightHeld) {
#if !SUPERSONIC_WINDOW_GLFW
    // Update() never calls this without GLFW; see there.
    (void)native;
    (void)viewportHovered;
    (void)rightHeld;
#else
    const bool middleHeld = glfwGetMouseButton(native, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;
    const bool leftHeld = glfwGetMouseButton(native, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    const bool altHeld = glfwGetKey(native, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(native, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;

    // The right button's look (or the 2D view's right-drag pan) owns the pointer for as long as it is held, so neither of these starts
    // under it and either ends when the right button goes down.
    const bool rightOwnsPointer = rightHeld || m_looking;

    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(native, &x, &y);

    // The pan: middle button, over the viewport to start and then wherever the cursor goes, in either projection. It WINS over the orbit
    // (an orbit in progress ends when the middle button goes down: two drags cannot both own the pointer).
    if (!m_panning) {
        if (middleHeld && viewportHovered && !rightOwnsPointer) {
            m_panning = true;
            m_orbiting = false;
            m_lastOrbitX = x;
            m_lastOrbitY = y;
        }
    } else if (!middleHeld || rightHeld) {
        m_panning = false;
    }

    // The orbit: Alt + left button, perspective only (a 2D view stays square to its plane). It begins on the click, over the viewport, and
    // then follows the cursor until the left button is let go, whether Alt still is or not. (OrbitStarts says why it is the click and not
    // "both are down".)
    const bool leftPressed = PressEdge(m_leftWasHeld, leftHeld);
    if (!m_orbiting) {
        if (OrbitStarts(altHeld, leftPressed, viewportHovered, rightOwnsPointer, m_panning, middleHeld, m_camera.isOrthographic())) {
            m_orbiting = true;
            m_lastOrbitX = x;
            m_lastOrbitY = y;
        }
    } else if (!leftHeld || rightHeld) {
        m_orbiting = false;
    }

    if (m_panning || m_orbiting) {
        const float dx = static_cast<float>(x - m_lastOrbitX);
        const float dy = static_cast<float>(y - m_lastOrbitY);   // screen Y grows down
        if (m_panning) PanBy(dx, dy);
        else OrbitBy(dx, dy);
        m_lastOrbitX = x;
        m_lastOrbitY = y;
    }
#endif
}

void EditorCamera::FocusOn(const glm::vec3& target, float distance) {
    m_camera.position = target - m_camera.front * distance;
    m_camera.updateCameraVectors();
    if (std::isfinite(distance)) m_orbitDistance = std::clamp(distance, kMinDollyDepth, kMaxDollyDepth);
}

// ---- S23: navigation -----------------------------------------------------------------------------------------------------

EditorCamera::Angles EditorCamera::AxisAngles(AxisView view) {
    switch (view) {
        case AxisView::Front:  return {-90.0f, 0.0f};
        case AxisView::Back:   return {90.0f, 0.0f};
        case AxisView::Left:   return {0.0f, 0.0f};
        case AxisView::Right:  return {180.0f, 0.0f};
        case AxisView::Top:    return {-90.0f, -kPolePitch};
        case AxisView::Bottom: return {-90.0f, kPolePitch};
    }
    return {-90.0f, 0.0f};
}

bool EditorCamera::IsAxisView(float yawDegrees, float pitchDegrees, AxisView& outWhich) {
    if (!std::isfinite(yawDegrees) || !std::isfinite(pitchDegrees)) return false;
    constexpr float kTolerance = 0.01f;
    const AxisView all[] = {AxisView::Front, AxisView::Back, AxisView::Left, AxisView::Right, AxisView::Top, AxisView::Bottom};
    const float yaw = wrapDegrees(yawDegrees);
    for (const AxisView view : all) {
        const Angles angles = AxisAngles(view);
        // 180 and -180 are the same yaw: compare the wrapped difference.
        const float yawGap = std::fabs(wrapDegrees(yaw - angles.yaw));
        if (yawGap <= kTolerance && std::fabs(pitchDegrees - angles.pitch) <= kTolerance) {
            outWhich = view;
            return true;
        }
    }
    return false;
}

bool EditorCamera::IsAxisView(float yawDegrees, float pitchDegrees) {
    AxisView ignored = AxisView::Front;
    return IsAxisView(yawDegrees, pitchDegrees, ignored);
}

EditorCamera::Pose EditorCamera::Orbit(const glm::vec3& position, float yaw, float pitch, const glm::vec3& pivot, float deltaYaw,
                                       float deltaPitch) {
    if (!isFinite3(position) || !isFinite3(pivot) || !std::isfinite(yaw) || !std::isfinite(pitch) || !std::isfinite(deltaYaw) ||
        !std::isfinite(deltaPitch)) {
        return {position, yaw, pitch};
    }

    const float newYaw = yaw + deltaYaw;
    const float newPitch = std::clamp(pitch + deltaPitch, -kPolePitch, kPolePitch);
    if (newYaw == yaw && newPitch == pitch) return {position, yaw, pitch};

    // The pivot's place in VIEW space is what is held. Where the eye stands is a consequence: its offset from the pivot, written in the
    // old camera's axes, is written again in the new camera's, so whatever turn the camera actually made (the pitch may have stopped
    // short of the one asked for) is the turn the eye makes round the pivot.
    const CameraComponent before = basisFor(yaw, pitch);
    const CameraComponent after = basisFor(newYaw, newPitch);
    const glm::vec3 offset = position - pivot;
    const glm::vec3 inView(glm::dot(offset, before.right), glm::dot(offset, before.up), glm::dot(offset, before.front));
    const glm::vec3 turned = after.right * inView.x + after.up * inView.y + after.front * inView.z;
    return {pivot + turned, newYaw, newPitch};
}

float EditorCamera::DollyDepth(const glm::vec3& eye, const glm::vec3& front, const glm::vec3& pivot) {
    if (!isFinite3(eye) || !isFinite3(front) || !isFinite3(pivot)) return kDollyDepthWhenUnknown;
    const float ahead = glm::dot(pivot - eye, front);
    if (ahead >= kMinDollyDepth) return std::min(ahead, kMaxDollyDepth);
    // The pivot is behind the eye, abeam of it or on it (the selection, flown past). Its depth along the view is no scale to move by there:
    // the floor made a dolly of 0 and a pan of 7 mm. How far away it is IS a scale, and 10 is the answer when it has none.
    const float distance = glm::length(pivot - eye);
    if (distance >= kMinDollyDepth) return std::min(distance, kMaxDollyDepth);
    return kDollyDepthWhenUnknown;
}

float EditorCamera::DollyOffset(float depth, float scroll) {
    if (!std::isfinite(depth) || !std::isfinite(scroll) || scroll == 0.0f) return 0.0f;
    const float from = std::clamp(depth, kMinDollyDepth, kMaxDollyDepth);
    const float to = std::clamp(from * std::pow(kDollyPerNotch, scroll), kMinDollyDepth, kMaxDollyDepth);
    return from - to;
}

float EditorCamera::WorldPerPixel(float fovDegrees, float depth, float viewportHeight) {
    if (!std::isfinite(fovDegrees) || !std::isfinite(depth) || !std::isfinite(viewportHeight)) return 0.0f;
    if (fovDegrees <= 0.0f || fovDegrees >= 180.0f || depth <= 0.0f) return 0.0f;
    const float pixels = std::max(viewportHeight, 1.0f);
    return 2.0f * std::tan(glm::radians(fovDegrees) * 0.5f) * depth / pixels;
}

float EditorCamera::FlySpeedAfterScroll(float current, float scroll) {
    if (!std::isfinite(current)) current = 6.0f;
    if (!std::isfinite(scroll)) scroll = 0.0f;
    return std::clamp(current * std::pow(kFlySpeedPerNotch, scroll), kMinFlySpeed, kMaxFlySpeed);
}

bool EditorCamera::OrthoKeyPan(bool rightHeld, bool looking) {
    return rightHeld && looking;
}

float EditorCamera::FramingDistance(float radius, float fovDegrees, float aspect) {
    if (!std::isfinite(radius) || radius <= 0.0f || !std::isfinite(fovDegrees) || fovDegrees <= 0.0f || fovDegrees >= 180.0f) return 0.0f;
    if (!std::isfinite(aspect) || aspect <= 0.0f) aspect = 1.0f;
    const float vertical = glm::radians(fovDegrees) * 0.5f;
    const float horizontal = std::atan(std::tan(vertical) * aspect);
    return radius / std::sin(std::min(vertical, horizontal));
}

EditorCamera::Framing EditorCamera::FrameBoundsFor(const CameraComponent& camera, const glm::vec3& boundsMin, const glm::vec3& boundsMax) {
    Framing framing{camera.position, camera.orthoHeight, camera.farPlane};
    if (!usableBox(boundsMin, boundsMax)) return framing;

    const glm::vec3 centre = (boundsMin + boundsMax) * 0.5f;
    const glm::vec3 half = (boundsMax - boundsMin) * 0.5f;
    // A box of no size (one point) is framed as a box half a metre in radius, or the eye would sit inside it.
    const float radius = std::max(glm::length(half), 0.5f);

    float distance = 0.0f;
    if (camera.isOrthographic()) {
        // The box's extent along the view's OWN right and up axes (the support of an axis-aligned box along a direction is the sum of its
        // half sizes weighted by the direction's components), so a box turned away from the view is not framed by its corners.
        const auto reach = [&](const glm::vec3& axis) { return std::fabs(axis.x) * half.x + std::fabs(axis.y) * half.y + std::fabs(axis.z) * half.z; };
        const float aspect = (std::isfinite(camera.aspect) && camera.aspect > 0.0f) ? camera.aspect : 1.0f;
        const float wanted = std::max(2.0f * reach(camera.up), 2.0f * reach(camera.right) / aspect) * kFramingMargin;
        framing.orthoHeight = std::clamp(wanted, kMinOrthoHeight, kMaxOrthoHeight);
        // Orthographic depth is only about clipping: stand clear of the whole box.
        distance = radius * 2.0f;
    } else {
        distance = std::max(FramingDistance(radius, camera.fov, camera.aspect) * kFramingMargin, radius * 1.5f);
    }

    framing.position = centre - camera.front * distance;
    // The far plane is what THIS box needs, down to the editor camera's own and no lower: it follows the scene both ways.
    framing.farPlane = std::max(kBaseFarPlane, (distance + radius) * kFarPlaneMargin);
    return framing;
}

glm::vec3 EditorCamera::Pivot() const {
    return m_hasPivotHint ? m_pivotHint : m_camera.position + m_camera.front * m_orbitDistance;
}

void EditorCamera::SetFlySpeed(float speed) {
    if (!std::isfinite(speed)) return;
    m_camera.movementSpeed = std::clamp(speed, kMinFlySpeed, kMaxFlySpeed);
}

void EditorCamera::SetAxisView(AxisView view) {
    const glm::vec3 pivot = Pivot();
    // A pivot that is not a number (a selection whose centre overflowed) would put the eye at NaN, and a view cannot be turned about nothing.
    if (!isFinite3(pivot)) return;
    float distance = glm::length(pivot - m_camera.position);
    if (!std::isfinite(distance) || distance < kMinDollyDepth) distance = m_orbitDistance;
    distance = std::clamp(distance, kMinDollyDepth, kMaxDollyDepth);

    const Angles angles = AxisAngles(view);
    m_camera.yaw = angles.yaw;
    m_camera.pitch = angles.pitch;
    m_camera.updateCameraVectors();
    m_camera.position = pivot - m_camera.front * distance;
    m_orbitDistance = distance;
}

void EditorCamera::OrbitBy(float dxPixels, float dyPixels) {
    // A 2D view is authored square to its plane; a drag that tilted it would put every later placement out of true, as looking is off there.
    if (m_camera.isOrthographic()) return;
    // The look's own signs (yaw follows x; pitch is minus y because screen y grows down), so a drag turns the view the way a right-drag does.
    const Pose pose = Orbit(m_camera.position, m_camera.yaw, m_camera.pitch, Pivot(), dxPixels * m_camera.mouseSensitivity,
                            -dyPixels * m_camera.mouseSensitivity);
    m_camera.position = pose.position;
    m_camera.yaw = pose.yaw;
    m_camera.pitch = pose.pitch;
    m_camera.updateCameraVectors();
}

void EditorCamera::PanBy(float dxPixels, float dyPixels) {
    const float perPixel = m_camera.isOrthographic()
                               ? m_camera.orthoHeight / m_viewportHeight
                               : WorldPerPixel(m_camera.fov, DollyDepth(m_camera.position, m_camera.front, Pivot()), m_viewportHeight);
    if (!std::isfinite(perPixel) || perPixel <= 0.0f) return;
    m_camera.position += PanOffset(perPixel, dxPixels, dyPixels, m_camera.right, m_camera.up);
}

void EditorCamera::DollyBy(float scroll) {
    if (m_camera.isOrthographic()) {
        m_camera.orthoHeight = ZoomedHeight(m_camera.orthoHeight, scroll);
        return;
    }
    const float depth = DollyDepth(m_camera.position, m_camera.front, Pivot());
    const float offset = DollyOffset(depth, scroll);
    m_camera.position += m_camera.front * offset;
    if (!m_hasPivotHint) m_orbitDistance = std::clamp(depth - offset, kMinDollyDepth, kMaxDollyDepth);
}

bool EditorCamera::FrameBounds(const glm::vec3& boundsMin, const glm::vec3& boundsMax) {
    if (!usableBox(boundsMin, boundsMax)) return false;
    const Framing framing = FrameBoundsFor(m_camera, boundsMin, boundsMax);
    m_camera.position = framing.position;
    m_camera.orthoHeight = framing.orthoHeight;
    m_camera.farPlane = framing.farPlane;
    const float distance = glm::length((boundsMin + boundsMax) * 0.5f - framing.position);
    if (std::isfinite(distance)) m_orbitDistance = std::clamp(distance, kMinDollyDepth, kMaxDollyDepth);
    return true;
}

} // namespace Supersonic
