#include "core/ScriptDebugBlock.hpp"

#include "core/DebugDraw.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>

namespace Supersonic {

namespace ScriptDebugBlock {

namespace {

// Everything a script draws goes through this: the layer of the world the block was made for, or nothing when there is none (headless, or a null opaque).
DebugTickLayer* layerOf(void* opaque) {
    if (opaque == nullptr) return nullptr;
    return static_cast<entt::registry*>(opaque)->ctx().find<DebugTickLayer>();
}

WorldShapePass passOf(const DebugTickLayer& layer) { return layer.depthTested ? WorldShapePass::DepthTested : WorldShapePass::Overlay; }

// A script's numbers go into a vertex buffer: any that is not finite draws nothing. False for a null pointer too.
bool read(const float* values, int count, float* out) {
    if (values == nullptr) return false;
    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(values[i])) return false;
        out[i] = values[i];
    }
    return true;
}

bool readVec3(const float* values, glm::vec3& out) { return read(values, 3, &out.x); }
bool readColor(const float* values, glm::vec4& out) { return read(values, 4, &out.x); }
bool readRadius(float radius) { return std::isfinite(radius) && radius > 0.0f; }

void line(void* opaque, const float* from, const float* to, const float* rgba) {
    DebugTickLayer* layer = layerOf(opaque);
    glm::vec3 a{}, b{};
    glm::vec4 color{};
    if (layer == nullptr || !readVec3(from, a) || !readVec3(to, b) || !readColor(rgba, color)) return;
    layer->shapes.AddLine(a, b, color, passOf(*layer));
}

void circle(void* opaque, const float* centre, float radius, const float* normal, const float* rgba) {
    DebugTickLayer* layer = layerOf(opaque);
    glm::vec3 c{}, n{};
    glm::vec4 color{};
    if (layer == nullptr || !readVec3(centre, c) || !readRadius(radius) || !readVec3(normal, n) || !(glm::length(n) > 0.0f) || !readColor(rgba, color)) return;
    layer->shapes.AddCircle(c, radius, color, 32, n, passOf(*layer));
}

void box(void* opaque, const float* min, const float* max, const float* rgba) {
    DebugTickLayer* layer = layerOf(opaque);
    glm::vec3 lo{}, hi{};
    glm::vec4 color{};
    if (layer == nullptr || !readVec3(min, lo) || !readVec3(max, hi) || !readColor(rgba, color)) return;
    layer->shapes.AddBox(lo, hi, color, passOf(*layer));
}

void sphere(void* opaque, const float* centre, float radius, const float* rgba) {
    DebugTickLayer* layer = layerOf(opaque);
    glm::vec3 c{};
    glm::vec4 color{};
    if (layer == nullptr || !readVec3(centre, c) || !readRadius(radius) || !readColor(rgba, color)) return;
    layer->shapes.AddSphere(c, radius, color, 24, passOf(*layer));
}

void capsule(void* opaque, const float* a, const float* b, float radius, const float* rgba) {
    DebugTickLayer* layer = layerOf(opaque);
    glm::vec3 first{}, second{};
    glm::vec4 color{};
    if (layer == nullptr || !readVec3(a, first) || !readVec3(b, second) || !readRadius(radius) || !readColor(rgba, color)) return;
    layer->shapes.AddCapsule(first, second, radius, color, 24, passOf(*layer));
}

void setDepthTested(void* opaque, int depthTested) {
    if (DebugTickLayer* layer = layerOf(opaque)) layer->depthTested = depthTested != 0;
}

} // namespace

SupersonicScriptDebug Make(entt::registry& registry) {
    return SupersonicScriptDebug{&registry, &line, &circle, &box, &sphere, &capsule, &setDepthTested};
}

void AppendTo(const DebugTickLayer& layer, WorldShapes& frame, DebugDrawStats& stats) {
    const std::size_t lines = frame.LineCount();
    const std::size_t dropped = frame.DroppedVertices();
    frame.Append(layer.shapes);
    stats.scriptLines = static_cast<uint32_t>(frame.LineCount() - lines);
    stats.droppedVertices += static_cast<uint32_t>(frame.DroppedVertices() - dropped);
}

} // namespace ScriptDebugBlock

} // namespace Supersonic
