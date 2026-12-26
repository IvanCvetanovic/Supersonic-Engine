#include "core/CursorDriver.hpp"

#include <cmath>

namespace Supersonic {

namespace {

// What a Confined pointer is given where the drawn cursor takes its place: nothing to see.
CursorImage blankImage() {
    CursorImage image;
    image.width = 16;
    image.height = 16;
    image.rgba.assign(16 * 16 * 4, 0);
    return PrepareCursorForSystem(std::move(image));
}

} // namespace

CursorPlan PlanCursor(const CursorSituation& s) {
    CursorPlan plan;
    if (!s.wanted || s.vetoed || !s.overGame || s.effective == CursorMode::Hidden || s.effective == CursorMode::Locked) return plan;
    if (s.hardware && !s.softwareAsked) {
        plan.path = CursorPath::Hardware;
        return plan;
    }
    plan.path = CursorPath::Software;
    if (s.effective == CursorMode::Confined) {
        plan.blankPointer = true;
    } else {
        plan.hidePointer = true;
    }
    return plan;
}

void CursorDriver::destroyHardware(uint64_t cursor, CursorDevice& device) {
    if (cursor == 0) return;
    device.DestroyHardware(cursor);
    // The window goes back to the arrow by itself when its cursor is destroyed, and the next one may have the same number.
    if (m_shown && *m_shown == cursor) m_shown.reset();
}

// Destroys what was made for a name that is not defined any more.
void CursorDriver::prune(const MouseCursors& cursors, CursorDevice& device) {
    const auto gone = [&cursors](const std::string& name) { return name != MouseCursors::kImageName && !cursors.Has(name); };
    for (auto it = m_hardware.begin(); it != m_hardware.end();) {
        if (gone(it->first)) {
            destroyHardware(it->second.handle, device);
            it = m_hardware.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_textures.begin(); it != m_textures.end();) {
        if (gone(it->first)) {
            if (it->second.handle != 0) device.DestroyTexture(it->second.handle);
            it = m_textures.erase(it);
        } else {
            ++it;
        }
    }
}

const CursorDriver::Made& CursorDriver::madeHardware(const std::string& name, uint64_t serial, float scale, const CursorImage& image, CursorDevice& device) {
    Made& made = m_hardware[name];
    if (made.serial == serial && made.scale == scale) return made;   // a refusal is remembered too (handle 0)
    destroyHardware(made.handle, device);
    const CursorImage scaled = PrepareCursorForSystem(ScaleCursor(image, scale));
    made = Made{serial, scale, device.CreateHardware(scaled), glm::vec2(scaled.width, scaled.height), glm::vec2(scaled.hotX, scaled.hotY)};
    return made;
}

const CursorDriver::Made& CursorDriver::madeTexture(const std::string& name, uint64_t serial, float scale, const CursorImage& image, CursorDevice& device) {
    Made& made = m_textures[name];
    if (made.serial == serial && made.scale == scale) return made;
    if (made.handle != 0) device.DestroyTexture(made.handle);
    const CursorImage scaled = ScaleCursor(image, scale);
    made = Made{serial, scale, device.CreateTexture(scaled), glm::vec2(scaled.width, scaled.height), glm::vec2(scaled.hotX, scaled.hotY)};
    return made;
}

uint64_t CursorDriver::blank(CursorDevice& device) {
    if (m_blank == 0 && !m_blankRefused) {
        m_blank = device.CreateHardware(blankImage());
        m_blankRefused = m_blank == 0;
    }
    return m_blank;
}

const CursorPlan& CursorDriver::Update(const MouseCursors& cursors, bool vetoed, bool overGame, CursorMode effective, CursorDevice& device) {
    prune(cursors, device);
    m_drawTexture = 0;

    const CursorImage* image = cursors.CurrentImage();
    const std::string& name = cursors.Current();
    const uint64_t serial = cursors.CurrentSerial();
    // The screen is asked only for a cursor that is wanted: on some desktops each answer is a round trip, and every game runs this every frame.
    float framebuffer = 1.0f;
    float hardwareScale = 1.0f;
    float softwareScale = 1.0f;
    if (image != nullptr) {
        const float scale = device.FramebufferScale();
        framebuffer = scale > 0.0f ? scale : 1.0f;
        hardwareScale = CursorScaleFor(*image, HardwareCursorScale(device.ContentScale(), framebuffer));
        softwareScale = CursorScaleFor(*image, SoftwareCursorScale(device.ContentScale()));
    }

    CursorSituation situation;
    situation.wanted = image != nullptr;
    situation.vetoed = vetoed;
    situation.overGame = overGame;
    situation.effective = effective;
    situation.softwareAsked = cursors.Software();
    situation.hardware = device.HasHardwareCursors();
    if (image != nullptr && situation.hardware) {
        // One refused before, for these pixels at this size, is not asked for again.
        const auto before = m_hardware.find(name);
        if (before != m_hardware.end() && before->second.serial == serial && before->second.scale == hardwareScale && before->second.handle == 0) {
            situation.hardware = false;
        }
    }
    m_plan = PlanCursor(situation);

    uint64_t window = 0;   // the hardware image the window is given
    if (m_plan.path == CursorPath::Hardware) {
        window = madeHardware(name, serial, hardwareScale, *image, device).handle;
        if (window == 0) {
            situation.hardware = false;
            m_plan = PlanCursor(situation);
        }
    }
    if (m_plan.path == CursorPath::Software) {
        const Made& made = madeTexture(name, serial, softwareScale, *image, device);
        if (made.handle == 0) {
            m_plan = CursorPlan{};   // nothing to draw: the system's pointer stays, never a hidden one and nothing
        } else {
            m_drawTexture = made.handle;
            m_drawSize = made.size / framebuffer;
            m_drawHot = made.hot / framebuffer;
            if (m_plan.blankPointer && device.HasHardwareCursors()) window = blank(device);
        }
    }

    if (m_plan.OwnsShape()) {
        if (!m_shown || *m_shown != window) {
            device.ShowHardware(window);
            m_shown = window;
        }
    } else if (m_shown) {
        if (*m_shown != 0) device.ShowHardware(0);
        m_shown.reset();
    }
    return m_plan;
}

std::optional<CursorQuad> CursorDriver::Quad(const glm::vec2& pointer) const {
    if (m_plan.path != CursorPath::Software || m_drawTexture == 0) return std::nullopt;
    // The hotspot on the pointer, on a whole unit so that the picture is not resampled.
    const glm::vec2 min = glm::floor(pointer - m_drawHot + 0.5f);
    return CursorQuad{m_drawTexture, min, min + m_drawSize};
}

void CursorDriver::Release(CursorDevice& device) {
    if (m_shown && *m_shown != 0) device.ShowHardware(0);
    m_shown.reset();
    for (const auto& [name, made] : m_hardware) {
        if (made.handle != 0) device.DestroyHardware(made.handle);
    }
    for (const auto& [name, made] : m_textures) {
        if (made.handle != 0) device.DestroyTexture(made.handle);
    }
    if (m_blank != 0) device.DestroyHardware(m_blank);
    m_hardware.clear();
    m_textures.clear();
    m_blank = 0;
    m_blankRefused = false;
    m_drawTexture = 0;
    m_plan = CursorPlan{};
}

} // namespace Supersonic
