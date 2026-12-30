// FIRST-PERSON AIM, RECOIL AND CAMERA FEEL (HP10, core/PlayerAim.hpp, core/CameraFeel.hpp). No window and no device.
//
// The golden tables are made by tools/aim_ref.py, a transcription of the same float operations in Python (tools/check.sh docs
// runs its --check), and never from the C++ under test.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/CameraFeel.hpp"
#include "core/CameraPresentation.hpp"
#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/Activation.hpp"
#include "core/RandomService.hpp"
#include "core/Input.hpp"
#include "core/InputRecording.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PlayerAim.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/TickInputProvider.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

namespace {

uint32_t bits(float value) {
    uint32_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

float floatOf(uint32_t value) {
    float out = 0.0f;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) { return bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.z) == bits(b.z); }

constexpr float kPi = 3.14159274101257324f;

// The angle between two directions, computed in double so that the measure is finer than what it measures.
double angleBetween(const glm::vec3& a, const glm::vec3& b) {
    const double dot = static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y + static_cast<double>(a.z) * b.z;
    const double cx = static_cast<double>(a.y) * b.z - static_cast<double>(a.z) * b.y;
    const double cy = static_cast<double>(a.z) * b.x - static_cast<double>(a.x) * b.z;
    const double cz = static_cast<double>(a.x) * b.y - static_cast<double>(a.y) * b.x;
    return std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), dot);
}

// ---- the process and the worlds ------------------------------------------------------------------------------------------------

// A host leaves the process's input and quit latch as it found them; the next one starts from a quiet frame.
void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

const char* const kMainScene = "assets/scenes/MainScene.scene";

LaunchOptions headlessOptions(int frames = 100000) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = kMainScene;
    options.maxFrames = frames;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_hp10_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

entt::entity makeEye(entt::registry& registry) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{"Eye"});
    registry.emplace<TransformComponent>(entity);
    registry.emplace<CameraComponent>(entity);
    EntityIds::Assign(registry, entity);
    return entity;
}

entt::entity byTag(entt::registry& registry, const std::string& name) {
    for (auto [entity, tag] : registry.view<const TagComponent>().each()) {
        if (tag.tag == name) return entity;
    }
    return entt::null;
}

PlayerAimComponent unusualAim() {
    PlayerAimComponent aim;
    aim.yaw = 1.2345678f;
    aim.pitch = -0.5432101f;
    aim.mouseSensitivity = 0.00401f;
    aim.stickRate = 2.5f;
    aim.pitchLimit = 1.0f;
    aim.invertPitch = true;
    aim.readsInput = false;
    aim.driveCamera = false;
    return aim;
}

RecoilComponent unusualRecoil() {
    RecoilComponent recoil;
    recoil.recovery = 7.5f;
    recoil.resetTicks = 4;
    recoil.pitch = 0.031f;
    recoil.yaw = -0.017f;
    recoil.pitchVelocity = 0.25f;
    recoil.yawVelocity = -0.125f;
    recoil.shots = 3;
    recoil.quietTicks = 2;
    return recoil;
}

// Written by tools/aim_ref.py: `python3 tools/aim_ref.py --write tests/test_playeraim.cpp`. Do not edit by hand.
// BEGIN GOLDEN aim-forward
constexpr size_t kForwardSamples = 12;
// yaw, pitch, then the forward vector's x, y, z (all as float bits).
constexpr uint32_t kForwardGolden[kForwardSamples][5] = {
    {0x00000000u, 0x00000000u, 0x3F800000u, 0x00000000u, 0x00000000u},
    {0xBFC90FDBu, 0x00000000u, 0xB33BBD2Eu, 0x00000000u, 0xBF800000u},
    {0x3FC90FDBu, 0x00000000u, 0xB33BBD2Eu, 0x00000000u, 0x3F800000u},
    {0x40490FDBu, 0x00000000u, 0xBF800000u, 0x00000000u, 0xB3BBBD2Eu},
    {0xC0490FDBu, 0x00000000u, 0xBF800000u, 0x00000000u, 0x33BBBD2Eu},
    {0x3E99999Au, 0x3F000000u, 0x3F56A082u, 0x3EF57744u, 0x3E84C8A8u},
    {0x40200000u, 0xBF99999Au, 0xBE94A247u, 0xBF6E9A1Fu, 0x3E5E10D0u},
    {0xC039999Au, 0x3FC00000u, 0xBD8CA999u, 0x3F7F5BD5u, 0xBC8AA3D3u},
    {0x3E32B8C2u, 0x3FC6D3F2u, 0x3C8CCC42u, 0x3F7FF605u, 0x3B469C9Bu},
    {0x3F800000u, 0xBFC6D3F2u, 0x3C1A7E74u, 0xBF7FF605u, 0x3C709C2Eu},
    {0x42C80000u, 0x3E800000u, 0x3F55E414u, 0x3E7D5777u, 0xBEFB3311u},
    {0x3A83126Fu, 0xBB03126Fu, 0x3F7FFFD6u, 0xBB031269u, 0x3A83125Du},
};
// END GOLDEN aim-forward

// BEGIN GOLDEN aim-spread
constexpr size_t kSpreadSamples = 7;
// yaw, pitch, half angle, u1, u2, then the direction's x, y, z (all as float bits).
constexpr uint32_t kSpreadGolden[kSpreadSamples][8] = {
    {0x00000000u, 0x00000000u, 0x3D4CCCCDu, 0x00000000u, 0x00000000u, 0x3F800000u, 0x00000000u, 0x00000000u},
    {0x00000000u, 0x00000000u, 0x3D4CCCCDu, 0x3F7D70A4u, 0x3E800000u, 0x3F7FAEEBu, 0x3D4BB06Du, 0xB1156065u},
    {0xBFC90FDBu, 0x00000000u, 0x3E99999Au, 0x3F000000u, 0x3F000000u, 0xBE5732B0u, 0xB29DD10Bu, 0xBF7A4877u},
    {0x3F333333u, 0x3ECCCCCDu, 0x3DCCCCCDu, 0x3E800000u, 0x3F400000u, 0x3F37ED82u, 0x3EAF9239u, 0x3F1AEB93u},
    {0x40000000u, 0xBF800000u, 0x3F800000u, 0x3F400000u, 0x3DCCCCCDu, 0xBF5BC91Fu, 0xBE9F7570u, 0x3ED08D5Fu},
    {0x00000000u, 0x3FC6D3F2u, 0x3E4CCCCDu, 0x3F19999Au, 0x3F666666u, 0x3DDCE876u, 0x3F7C7EAAu, 0x3DFF7C5Du},
    {0x3FA66666u, 0x3E4CCCCDu, 0x40400000u, 0x3F666666u, 0x3EA8F5C3u, 0x3D45316Eu, 0x3EBC9383u, 0xBF6DAF34u},
};
// END GOLDEN aim-spread

// BEGIN GOLDEN aim-spring
constexpr size_t kSpringRuns = 3;
constexpr size_t kSpringSteps = 12;
// Run r starts at x0, v0 with omega (the first three bits); steps at 1/60 s give x, v pairs.
constexpr uint32_t kSpringStart[kSpringRuns][3] = {
    {0x3DCCCCCDu, 0x00000000u, 0x41400000u},
    {0x00000000u, 0x40000000u, 0x41C80000u},
    {0xBD4CCCCDu, 0xBE99999Au, 0x40800000u},
};
constexpr uint32_t kSpringGolden[kSpringRuns][kSpringSteps][2] = {
    {{0x3DC93617u, 0xBE493617u}, {0x3DC031B6u, 0xBEA4BCE4u}, {0x3DB3D5AAu, 0xBECA505Du}, {0x3DA5A403u, 0xBEDCDAADu}, {0x3D96AEF8u, 0xBEE20673u}, {0x3D87B4C4u, 0xBEDE1085u}, {0x3D726A2Eu, 0xBED41CE8u}, {0x3D570305u, 0xBEC678F1u}, {0x3D3D93FCu, 0xBEB6CEB3u}, {0x3D264CD1u, 0xBEA64CD1u}, {0x3D113B63u, 0xBE95C53Eu}, {0x3CFCACCEu, 0xBE85C4E5u}},
    {{0x3CB40443u, 0x3F44E4A8u}, {0x3CED593Cu, 0x3E1457C3u}, {0x3CEAB469u, 0xBE12B0C5u}, {0x3CCE4D72u, 0xBE80F068u}, {0x3CAA00F5u, 0xBE8A20C8u}, {0x3C867CF0u, 0xBE7C2A43u}, {0x3C4EDF8Fu, 0xBE546A1Fu}, {0x3C1BDCADu, 0xBE2A795Eu}, {0x3BE73053u, 0xBE0473B0u}, {0x3BA957E6u, 0xBDC91862u}, {0x3B759A88u, 0xBD96037Bu}, {0x3B30A193u, 0xBD5CC9F9u}},
    {{0xBD5F8618u, 0xBE7F74AFu}, {0xBD6EFB0Du, 0xBE511BACu}, {0xBD7B839Bu, 0xBE27AD13u}, {0xBD82B7EBu, 0xBE02B7ECu}, {0xBD86844Du, 0xBDC3A92Cu}, {0xBD894813u, 0xBD894814u}, {0xBD8B2152u, 0xBD2B3CB6u}, {0xBD8C2B59u, 0xBCA0318Eu}, {0xBD8C7EEBu, 0xB1B39E0Au}, {0xBD8C3275u, 0x3C8C3273u}, {0xBD8B5A42u, 0x3D0327C5u}, {0xBD8A08AAu, 0x3D380B8Eu}},
};
// END GOLDEN aim-spring

} // namespace

// ---- the pure functions ---------------------------------------------------------------------------------------------------------

static void testTheForwardTableIsReproducedBitForBit() {
    for (size_t i = 0; i < kForwardSamples; ++i) {
        const float yaw = floatOf(kForwardGolden[i][0]);
        const float pitch = floatOf(kForwardGolden[i][1]);
        const glm::vec3 f = PlayerAim::Forward(yaw, pitch);
        CHECK_MSG(bits(f.x) == kForwardGolden[i][2] && bits(f.y) == kForwardGolden[i][3] && bits(f.z) == kForwardGolden[i][4],
                  "forward row " + std::to_string(i) + " got " + std::to_string(f.x) + " " + std::to_string(f.y) + " " + std::to_string(f.z));
    }
    // CONTROL: the table is not satisfied by any direction. With the pitch negated every row that has a pitch gives another y.
    int pitched = 0;
    int differed = 0;
    for (size_t i = 0; i < kForwardSamples; ++i) {
        const float pitch = floatOf(kForwardGolden[i][1]);
        if (pitch == 0.0f) continue;
        ++pitched;
        if (bits(PlayerAim::Forward(floatOf(kForwardGolden[i][0]), -pitch).y) != kForwardGolden[i][3]) ++differed;
    }
    CHECK_MSG(pitched > 3 && differed == pitched, "control: a negated pitch is seen, " + std::to_string(differed) + " of " + std::to_string(pitched));
}

static void testForwardIsTheCamerasConvention() {
    CHECK_NEAR(PlayerAim::Forward(-kPi / 2.0f, 0.0f).z, -1.0f);
    CHECK(PlayerAim::Forward(-kPi / 2.0f + 0.1f, 0.0f).x > 0.0f);   // yaw growing turns right, seen from -Z
    CHECK(PlayerAim::Forward(0.0f, 0.5f).y > 0.0f);
    // The same direction the camera's own (libm) vectors give, to within float noise, over a sweep of its degrees.
    float worst = 0.0f;
    float worstLength = 0.0f;
    for (int yaw = -180; yaw <= 180; yaw += 15) {
        for (int pitch = -89; pitch <= 89; pitch += 11) {
            CameraComponent camera;
            camera.yaw = static_cast<float>(yaw);
            camera.pitch = static_cast<float>(pitch);
            camera.updateCameraVectors();
            const glm::vec3 f = PlayerAim::Forward(camera.yaw * (kPi / 180.0f), camera.pitch * (kPi / 180.0f));
            worst = std::max(worst, std::max(std::fabs(f.x - camera.front.x), std::max(std::fabs(f.y - camera.front.y), std::fabs(f.z - camera.front.z))));
            worstLength = std::max(worstLength, std::fabs(std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z) - 1.0f));
        }
    }
    CHECK_MSG(worst < 1e-5f, "worst component difference from the camera " + std::to_string(worst));
    CHECK_MSG(worstLength < 1e-6f, "worst length error " + std::to_string(worstLength));
    const glm::vec3 bad = PlayerAim::Forward(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity());
    CHECK(std::isfinite(bad.x) && std::isfinite(bad.y) && std::isfinite(bad.z));
}

static void testTheSpreadTableIsReproducedBitForBit() {
    for (size_t i = 0; i < kSpreadSamples; ++i) {
        const glm::vec3 forward = PlayerAim::Forward(floatOf(kSpreadGolden[i][0]), floatOf(kSpreadGolden[i][1]));
        const glm::vec3 d = PlayerAim::SpreadCone(forward, floatOf(kSpreadGolden[i][2]), floatOf(kSpreadGolden[i][3]), floatOf(kSpreadGolden[i][4]));
        CHECK_MSG(bits(d.x) == kSpreadGolden[i][5] && bits(d.y) == kSpreadGolden[i][6] && bits(d.z) == kSpreadGolden[i][7],
                  "spread row " + std::to_string(i) + " got " + std::to_string(d.x) + " " + std::to_string(d.y) + " " + std::to_string(d.z));
    }
}

static void testSpreadStaysInItsCone() {
    const glm::vec3 forwards[] = {PlayerAim::Forward(0.4f, 0.2f), PlayerAim::Forward(2.0f, -1.3f), glm::vec3(0.0f, 1.0f, 0.0f)};
    const float half = 0.2f;
    for (const glm::vec3& forward : forwards) {
        double widest = 0.0;
        int beyondHalfOfIt = 0;
        bool inside = true;
        bool unit = true;
        for (int i = 0; i < 64; ++i) {
            for (int j = 0; j < 64; ++j) {
                const float u1 = (static_cast<float>(i) + 0.5f) / 64.0f;
                const float u2 = static_cast<float>(j) / 64.0f;
                const glm::vec3 d = PlayerAim::SpreadCone(forward, half, u1, u2);
                const double angle = angleBetween(forward, d);
                widest = std::max(widest, angle);
                if (angle > static_cast<double>(half) * 0.5) ++beyondHalfOfIt;
                if (angle > static_cast<double>(half) + 1e-6) inside = false;
                if (std::fabs(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) - 1.0f) > 1e-5f) unit = false;
            }
        }
        CHECK(inside);
        CHECK(unit);
        CHECK_MSG(widest > static_cast<double>(half) * 0.98, "the cone is used up to its edge, widest " + std::to_string(widest));
        // CONTROL: the same draws do leave a cone of half the angle (about three quarters of a uniform cap is outside it), so
        // the bound above could have failed.
        CHECK_MSG(beyondHalfOfIt > 2500 && beyondHalfOfIt < 3600, "draws past half the angle " + std::to_string(beyondHalfOfIt));
    }
    const glm::vec3 f = PlayerAim::Forward(0.4f, 0.2f);
    CHECK(sameBits(PlayerAim::SpreadCone(f, 0.0f, 0.7f, 0.3f), f));
    CHECK(sameBits(PlayerAim::SpreadCone(f, -1.0f, 0.7f, 0.3f), f));
    CHECK(sameBits(PlayerAim::SpreadCone(f, std::numeric_limits<float>::quiet_NaN(), 0.7f, 0.3f), f));
}

static void testTheSpringTableIsReproducedBitForBit() {
    const float step = 1.0f / 60.0f;
    for (size_t run = 0; run < kSpringRuns; ++run) {
        float x = floatOf(kSpringStart[run][0]);
        float v = floatOf(kSpringStart[run][1]);
        const float omega = floatOf(kSpringStart[run][2]);
        for (size_t n = 0; n < kSpringSteps; ++n) {
            PlayerAim::SpringStep(x, v, omega, step);
            CHECK_MSG(bits(x) == kSpringGolden[run][n][0] && bits(v) == kSpringGolden[run][n][1],
                      "spring run " + std::to_string(run) + " step " + std::to_string(n) + " got " + std::to_string(x) + " " + std::to_string(v));
        }
    }
}

static void testTheSpringFollowsTheClosedForm() {
    const double x0 = 0.2;
    const double v0 = 1.5;
    const double omega = 12.0;
    const float step = 1.0f / 60.0f;
    float x = static_cast<float>(x0);
    float v = static_cast<float>(v0);
    double worstX = 0.0;
    double worstV = 0.0;
    double worstAtTwiceTheOmega = 0.0;
    for (int n = 1; n <= 120; ++n) {
        PlayerAim::SpringStep(x, v, static_cast<float>(omega), step);
        const double t = n * static_cast<double>(step);
        const double e = std::exp(-omega * t);
        worstX = std::max(worstX, std::fabs(static_cast<double>(x) - (x0 + (v0 + omega * x0) * t) * e));
        worstV = std::max(worstV, std::fabs(static_cast<double>(v) - (v0 - (v0 + omega * x0) * omega * t) * e));
        const double e2 = std::exp(-2.0 * omega * t);
        worstAtTwiceTheOmega = std::max(worstAtTwiceTheOmega, std::fabs(static_cast<double>(x) - (x0 + (v0 + 2.0 * omega * x0) * t) * e2));
    }
    CHECK_MSG(worstX < 1e-5, "value off the closed form by " + std::to_string(worstX));
    CHECK_MSG(worstV < 1e-4, "velocity off the closed form by " + std::to_string(worstV));
    CHECK_MSG(worstAtTwiceTheOmega > 1e-2, "control: twice the omega does not fit, " + std::to_string(worstAtTwiceTheOmega));

    // The step is exact for the spring: half the step twice as often lands in the same place.
    float a = 0.1f, va = -0.7f, b = 0.1f, vb = -0.7f;
    for (int n = 0; n < 30; ++n) PlayerAim::SpringStep(a, va, 9.0f, 1.0f / 30.0f);
    for (int n = 0; n < 60; ++n) PlayerAim::SpringStep(b, vb, 9.0f, 1.0f / 60.0f);
    CHECK_MSG(std::fabs(a - b) < 1e-6f && std::fabs(va - vb) < 1e-5f, std::to_string(a) + " " + std::to_string(b));

    // No time, no change; no spring, the value drifts at its velocity; and a spring at rest is exactly at rest.
    float x1 = 0.5f, v1 = 2.0f;
    PlayerAim::SpringStep(x1, v1, 10.0f, 0.0f);
    PlayerAim::SpringStep(x1, v1, 10.0f, -1.0f);
    CHECK(x1 == 0.5f && v1 == 2.0f);
    PlayerAim::SpringStep(x1, v1, 0.0f, 0.5f);
    CHECK_NEAR(x1, 1.5f);
    CHECK(v1 == 2.0f);
    // A spring past what a float can carry is at rest, and no number that is not one is left in a world that is hashed and saved.
    for (const float stiff : {1.0e25f, std::numeric_limits<float>::max()}) {
        for (const float from : {0.1f, -0.1f, 0.0f}) {
            float position = from, velocity = 1.0f;
            PlayerAim::SpringStep(position, velocity, stiff, 1.0f / 60.0f);
            CHECK_MSG(position == 0.0f && velocity == 0.0f,
                      "omega " + std::to_string(stiff) + " from " + std::to_string(from) + ": " + std::to_string(position) + " " + std::to_string(velocity));
        }
    }
    float rest = 0.3f, restVelocity = 0.0f;
    for (int n = 0; n < 200; ++n) PlayerAim::SpringStep(rest, restVelocity, 12.0f, 1.0f / 60.0f);
    CHECK_MSG(rest == 0.0f && restVelocity == 0.0f, "a settled spring is exactly zero, got " + std::to_string(rest));
}

static void testWrappingAndTheLimit() {
    for (const float inside : {0.0f, -0.0f, 1.0f, -1.0f, 3.14f, -kPi}) CHECK(bits(PlayerAim::WrapAngle(inside)) == bits(inside));
    CHECK_NEAR(PlayerAim::WrapAngle(kPi), -kPi);
    CHECK_NEAR(PlayerAim::WrapAngle(1.5f * kPi), -0.5f * kPi);
    CHECK_NEAR(PlayerAim::WrapAngle(-1.5f * kPi), 0.5f * kPi);
    CHECK_NEAR(PlayerAim::WrapAngle(7.0f * kPi + 0.25f), -kPi + 0.25f);
    CHECK(PlayerAim::WrapAngle(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
    CHECK(PlayerAim::WrapAngle(std::numeric_limits<float>::infinity()) == 0.0f);
    for (int i = -2000; i <= 2000; ++i) {
        const float w = PlayerAim::WrapAngle(static_cast<float>(i) * 0.37f);
        if (!(w >= -kPi && w < kPi)) { CHECK_MSG(false, "wrapped out of range " + std::to_string(w)); break; }
    }
    CHECK_NEAR(PlayerAim::PitchLimit(1.0f), 1.0f);
    CHECK_NEAR(PlayerAim::PitchLimit(10.0f), PlayerAim::kMaxPitch);
    CHECK(PlayerAim::PitchLimit(-1.0f) == 0.0f);
    CHECK_NEAR(PlayerAim::PitchLimit(std::numeric_limits<float>::quiet_NaN()), 1.5533431f);
}

// ---- the data ---------------------------------------------------------------------------------------------------------------------

static void testTheComponentsRoundTripAScene() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity eye = makeEye(registry);
    registry.emplace<PlayerAimComponent>(eye, unusualAim());
    registry.emplace<RecoilComponent>(eye, unusualRecoil());
    const std::string text = SceneSerializer::SerializeSnapshot(registry);

    entt::registry back;
    EntityIds::Attach(back);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
    CHECK_MSG(loaded.ok, loaded.message);
    const entt::entity again = byTag(back, "Eye");
    CHECK(again != entt::null);
    const auto* aim = back.try_get<PlayerAimComponent>(again);
    const auto* recoil = back.try_get<RecoilComponent>(again);
    CHECK(aim != nullptr && recoil != nullptr);
    if (aim == nullptr || recoil == nullptr) return;
    const PlayerAimComponent wanted = unusualAim();
    CHECK(bits(aim->yaw) == bits(wanted.yaw));
    CHECK(bits(aim->pitch) == bits(wanted.pitch));
    CHECK(bits(aim->mouseSensitivity) == bits(wanted.mouseSensitivity));
    CHECK(bits(aim->stickRate) == bits(wanted.stickRate));
    CHECK(bits(aim->pitchLimit) == bits(wanted.pitchLimit));
    CHECK(aim->invertPitch == wanted.invertPitch);
    CHECK(aim->readsInput == wanted.readsInput);
    CHECK(aim->driveCamera == wanted.driveCamera);
    CHECK(bits(recoil->recovery) == bits(7.5f));
    CHECK(recoil->resetTicks == 4u);
    // The running state is not scene data.
    CHECK(recoil->pitch == 0.0f && recoil->yaw == 0.0f && recoil->pitchVelocity == 0.0f && recoil->yawVelocity == 0.0f);
    CHECK(recoil->shots == 0u && recoil->quietTicks == 0u);

    // CONTROL: a changed authored value is seen in the text.
    registry.get<PlayerAimComponent>(eye).yaw = 1.25f;
    CHECK(SceneSerializer::SerializeSnapshot(registry) != text);

    // A camera with neither component is written with neither key.
    entt::registry plain;
    EntityIds::Attach(plain);
    makeEye(plain);
    const std::string plainText = SceneSerializer::SerializeSnapshot(plain);
    CHECK(plainText.find("PlayerAim") == std::string::npos);
    CHECK(plainText.find("\"Recoil\"") == std::string::npos);
}

static void testTheHashSeesTheAimAndTheRecoil() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity eye = makeEye(registry);
    const uint64_t without = StateHash::Compute(registry);
    registry.emplace<PlayerAimComponent>(eye);
    const uint64_t withAim = StateHash::Compute(registry);
    CHECK(withAim != without);
    auto& aim = registry.get<PlayerAimComponent>(eye);
    aim.yaw += 0.25f;
    CHECK(StateHash::Compute(registry) != withAim);
    aim.yaw -= 0.25f;
    CHECK(StateHash::Compute(registry) == withAim);
    aim.pitch = 0.25f;
    CHECK(StateHash::Compute(registry) != withAim);
    aim.pitch = 0.0f;
    // What a scene authors and no tick writes is not state (as for the camera rig).
    aim.mouseSensitivity = 1.0f;
    aim.invertPitch = true;
    CHECK(StateHash::Compute(registry) == withAim);

    registry.emplace<RecoilComponent>(eye);
    const uint64_t withRecoil = StateHash::Compute(registry);
    CHECK(withRecoil != withAim);
    auto& recoil = registry.get<RecoilComponent>(eye);
    const auto moved = [&](auto change) {
        const RecoilComponent kept = recoil;
        change(recoil);
        const uint64_t hash = StateHash::Compute(registry);
        recoil = kept;
        return hash != withRecoil && StateHash::Compute(registry) == withRecoil;
    };
    CHECK(moved([](RecoilComponent& r) { r.pitch = 0.01f; }));
    CHECK(moved([](RecoilComponent& r) { r.yaw = 0.01f; }));
    CHECK(moved([](RecoilComponent& r) { r.pitchVelocity = 0.01f; }));
    CHECK(moved([](RecoilComponent& r) { r.yawVelocity = 0.01f; }));
    CHECK(moved([](RecoilComponent& r) { r.shots = 1; }));
    CHECK(moved([](RecoilComponent& r) { r.quietTicks = 1; }));
}

static void testARuntimeSlotBringsTheAimAndTheRecoilBack() {
    const fs::path folder = scratch("slot");
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "aim";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    std::string savedBlock;
    uint64_t savedHash = 0;
    {
        SimulationHost host(headlessOptions());
        host.RunFrames(3);
        const entt::entity camera = FindPrimaryCamera(host.Registry());
        CHECK(camera != entt::null);
        host.Registry().emplace<PlayerAimComponent>(camera, unusualAim());
        host.Registry().emplace<RecoilComponent>(camera, unusualRecoil());
        const sg::WriteResult written = sg::Write(folder, "aim", host.Registry(), write);
        CHECK_MSG(written.ok, written.error);
        savedHash = host.Hash();
    }
    restProcess();
    {
        SimulationHost host(headlessOptions());
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "aim", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        const entt::entity camera = FindPrimaryCamera(host.Registry());
        const auto* aim = camera != entt::null ? host.Registry().try_get<PlayerAimComponent>(camera) : nullptr;
        const auto* recoil = camera != entt::null ? host.Registry().try_get<RecoilComponent>(camera) : nullptr;
        CHECK(aim != nullptr && recoil != nullptr);
        if (aim != nullptr && recoil != nullptr) {
            const RecoilComponent wanted = unusualRecoil();
            CHECK(bits(aim->yaw) == bits(unusualAim().yaw) && bits(aim->pitch) == bits(unusualAim().pitch));
            CHECK(bits(recoil->pitch) == bits(wanted.pitch) && bits(recoil->yaw) == bits(wanted.yaw));
            CHECK(bits(recoil->pitchVelocity) == bits(wanted.pitchVelocity) && bits(recoil->yawVelocity) == bits(wanted.yawVelocity));
            CHECK(recoil->shots == wanted.shots && recoil->quietTicks == wanted.quietTicks);
        }
        CHECK_MSG(host.Hash() == savedHash, "the restored world hashes as the saved one");
    }
    restProcess();
}

// ---- the tick's system -------------------------------------------------------------------------------------------------------------

// One tick's input, fed as a replay feeds it: what the system reads is exactly what a recording holds.
struct FedTick {
    FedTick(const glm::vec2& mouse, float lookX, float lookY) {
        Input::TickInput input;
        input.mouseDelta = mouse;
        input.axes = {{"LookX", lookX}, {"LookY", lookY}};
        Input::BeginReplayedTick(input);
    }
    ~FedTick() { Input::EndReplayedTick(); }
    FedTick(const FedTick&) = delete;
    FedTick& operator=(const FedTick&) = delete;
};

constexpr float kTick = 1.0f / 60.0f;

void step(entt::registry& registry, const glm::vec2& mouse, float lookX = 0.0f, float lookY = 0.0f, float dt = kTick) {
    const FedTick fed(mouse, lookX, lookY);
    PlayerAimSystem::Update(registry, dt);
}

struct AimWorld {
    entt::registry registry;
    entt::entity eye{entt::null};
    AimWorld() {
        EntityIds::Attach(registry);
        eye = makeEye(registry);
        registry.emplace<PlayerAimComponent>(eye);
    }
    PlayerAimComponent& aim() { return registry.get<PlayerAimComponent>(eye); }
    CameraComponent& camera() { return registry.get<CameraComponent>(eye); }
};

static void testTheTickTurnsTheAimByTheMouseAndTheAxes() {
    AimWorld w;
    step(w.registry, glm::vec2(10.0f, -5.0f), 0.5f, 1.0f);
    const float sensitivity = w.aim().mouseSensitivity;
    const float rate = w.aim().stickRate;
    CHECK(std::fabs(w.aim().yaw - (-kPi / 2.0f + 10.0f * sensitivity + 0.5f * rate * kTick)) < 1e-6f);
    CHECK(std::fabs(w.aim().pitch - (5.0f * sensitivity + 1.0f * rate * kTick)) < 1e-6f);
    // The camera is what the aim says, degrees and vectors, and it keeps its own position.
    CHECK(std::fabs(w.camera().yaw - w.aim().yaw * 57.29577951308232f) < 1e-4f);
    CHECK(std::fabs(w.camera().pitch - w.aim().pitch * 57.29577951308232f) < 1e-4f);
    CHECK(sameBits(w.camera().front, PlayerAim::Forward(w.aim().yaw, w.aim().pitch)));
    CHECK(std::fabs(glm::dot(w.camera().front, w.camera().right)) < 1e-6f && w.camera().right.y == 0.0f);
    CHECK(w.camera().up.y > 0.9f);
    CHECK(w.camera().position == CameraComponent{}.position);

    // CONTROL: a tick with no movement turns nothing.
    const uint32_t yaw = bits(w.aim().yaw);
    const uint32_t pitch = bits(w.aim().pitch);
    step(w.registry, glm::vec2(0.0f));
    CHECK(bits(w.aim().yaw) == yaw && bits(w.aim().pitch) == pitch);

    w.aim().invertPitch = true;
    const float before = w.aim().pitch;
    step(w.registry, glm::vec2(0.0f, -5.0f), 0.0f, 0.5f);
    CHECK(std::fabs(w.aim().pitch - (before - 5.0f * sensitivity - 0.5f * rate * kTick)) < 1e-6f);
    w.aim().invertPitch = false;

    // Past the limit, and round the turn.
    step(w.registry, glm::vec2(0.0f, -100000.0f));
    CHECK(bits(w.aim().pitch) == bits(PlayerAim::PitchLimit(w.aim().pitchLimit)));
    CHECK(w.camera().pitch < 89.1f);
    step(w.registry, glm::vec2(0.0f, 100000.0f));
    CHECK(bits(w.aim().pitch) == bits(-PlayerAim::PitchLimit(w.aim().pitchLimit)));
    step(w.registry, glm::vec2(5000.0f, 0.0f));
    CHECK(w.aim().yaw >= -kPi && w.aim().yaw < kPi);

    // A movement that is not a number turns nothing and leaves a camera that is finite.
    const uint32_t keptYaw = bits(w.aim().yaw);
    const uint32_t keptPitch = bits(w.aim().pitch);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    step(w.registry, glm::vec2(nan, std::numeric_limits<float>::infinity()), nan, nan);
    CHECK(bits(w.aim().yaw) == keptYaw && bits(w.aim().pitch) == keptPitch);
    CHECK(std::isfinite(w.camera().front.x) && std::isfinite(w.camera().front.y) && std::isfinite(w.camera().front.z));
}

// A live run: a frame's movement belongs to ONE tick, however many ticks that frame runs (S4's latch, which the system reads).
static void testATickTakesTheFramesMovementOnce() {
    restProcess();
    {
        AimWorld w;
        RawInputState frame;
        frame.mousePosition = glm::vec2(10.0f, 0.0f);
        Input::Update(frame);       // a frame in which the pointer moved ten pixels
        Input::BeginTickInput();    // its first tick
        PlayerAimSystem::Update(w.registry, kTick);
        const float once = w.aim().yaw;
        CHECK(std::fabs(once - (-kPi / 2.0f + 10.0f * w.aim().mouseSensitivity)) < 1e-6f);
        Input::BeginTickInput();    // a second tick of the same frame
        PlayerAimSystem::Update(w.registry, kTick);
        CHECK(bits(w.aim().yaw) == bits(once));
    }
    restProcess();
}

static void testAddingAnAimDoesNotTurnTheView() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity eye = makeEye(registry);
    auto& camera = registry.get<CameraComponent>(eye);
    camera.yaw = 725.0f;   // five degrees past two whole turns
    camera.pitch = -20.0f;
    camera.updateCameraVectors();
    const glm::vec3 front = camera.front;
    PlayerAimComponent& aim = PlayerAimSystem::Attach(registry, eye);
    CHECK(std::fabs(aim.yaw - 5.0f * kPi / 180.0f) < 1e-4f);
    CHECK(std::fabs(aim.pitch + 20.0f * kPi / 180.0f) < 1e-6f);
    step(registry, glm::vec2(0.0f));
    CHECK(angleBetween(front, registry.get<CameraComponent>(eye).front) < 1e-5);
    // A second Attach keeps what the aim has become.
    registry.get<PlayerAimComponent>(eye).yaw = 1.0f;
    CHECK(PlayerAimSystem::Attach(registry, eye).yaw == 1.0f);
    // Past the limit, and with no camera.
    const entt::entity steep = makeEye(registry);
    registry.get<CameraComponent>(steep).pitch = 100.0f;
    CHECK(bits(PlayerAimSystem::Attach(registry, steep).pitch) == bits(PlayerAim::PitchLimit(PlayerAimComponent{}.pitchLimit)));
    const entt::entity bare = registry.create();
    const PlayerAimComponent& plain = PlayerAimSystem::Attach(registry, bare);
    CHECK(bits(plain.yaw) == bits(PlayerAimComponent{}.yaw) && plain.pitch == 0.0f);
}

static void testWhatDoesNotTurn() {
    AimWorld w;
    w.aim().readsInput = false;
    step(w.registry, glm::vec2(50.0f, 50.0f), 1.0f, 1.0f);
    CHECK(bits(w.aim().yaw) == bits(PlayerAimComponent{}.yaw) && w.aim().pitch == 0.0f);
    PlayerAimSystem::Look(w.aim(), 0.25f, -0.5f);
    CHECK(std::fabs(w.aim().yaw - (-kPi / 2.0f + 0.25f)) < 1e-6f && std::fabs(w.aim().pitch + 0.5f) < 1e-6f);
    w.aim().readsInput = true;

    Activation::SetActive(w.registry, w.eye, false);
    const uint32_t yaw = bits(w.aim().yaw);
    step(w.registry, glm::vec2(50.0f, 0.0f));
    CHECK(bits(w.aim().yaw) == yaw);
    Activation::SetActive(w.registry, w.eye, true);

    w.aim().driveCamera = false;
    const glm::vec3 front = w.camera().front;
    const float cameraYaw = w.camera().yaw;
    step(w.registry, glm::vec2(50.0f, 0.0f));
    CHECK(bits(w.aim().yaw) != yaw);
    CHECK(sameBits(w.camera().front, front) && w.camera().yaw == cameraYaw);
}

static void testAKickIsAnOffsetThatSpringsBack() {
    AimWorld w;
    CHECK(!PlayerAimSystem::Kick(w.registry, w.eye, 0.1f, 0.0f));   // no RecoilComponent
    auto& recoil = w.registry.emplace<RecoilComponent>(w.eye);
    recoil.resetTicks = 3;
    w.aim().pitch = 0.1f;
    const uint32_t aimYaw = bits(w.aim().yaw);
    const uint32_t aimPitch = bits(w.aim().pitch);
    CHECK(PlayerAimSystem::Kick(w.registry, w.eye, 0.02f, -0.01f));
    CHECK(recoil.pitch == 0.02f && recoil.yaw == -0.01f && recoil.shots == 1u && recoil.quietTicks == 0u);
    // The offset is apart from the aim: the player's own yaw and pitch are what they were.
    CHECK(bits(w.aim().yaw) == aimYaw && bits(w.aim().pitch) == aimPitch);
    glm::vec3 direction(0.0f);
    CHECK(PlayerAimSystem::Direction(w.registry, w.eye, direction));
    CHECK(sameBits(direction, PlayerAim::Forward(w.aim().yaw - 0.01f, w.aim().pitch + 0.02f)));
    CHECK(sameBits(w.camera().front, direction));
    CHECK(PlayerAimSystem::Kick(w.registry, w.eye, 0.02f, 0.0f));
    CHECK(recoil.shots == 2u && std::fabs(recoil.pitch - 0.04f) < 1e-7f);

    // The tick is the spring, step for step, and the shot count starts again after resetTicks quiet ticks.
    float pitch = recoil.pitch, pitchVelocity = recoil.pitchVelocity, yaw = recoil.yaw, yawVelocity = recoil.yawVelocity;
    for (int tick = 1; tick <= 5; ++tick) {
        step(w.registry, glm::vec2(0.0f));
        PlayerAim::SpringStep(pitch, pitchVelocity, recoil.recovery, kTick);
        PlayerAim::SpringStep(yaw, yawVelocity, recoil.recovery, kTick);
        CHECK(bits(recoil.pitch) == bits(pitch) && bits(recoil.yaw) == bits(yaw) && bits(recoil.pitchVelocity) == bits(pitchVelocity) &&
              bits(recoil.yawVelocity) == bits(yawVelocity));
        CHECK(recoil.shots == (tick < 3 ? 2u : 0u));
    }
    CHECK(recoil.pitch < 0.04f && recoil.pitch > 0.0f);
    CHECK(recoil.quietTicks == 3u);

    // No time, no recovery and no count.
    const float kept = recoil.pitch;
    step(w.registry, glm::vec2(0.0f), 0.0f, 0.0f, 0.0f);
    CHECK(recoil.pitch == kept && recoil.quietTicks == 3u);

    // The drawn and shot direction never passes the pitch limit, however hard the kick.
    CHECK(PlayerAimSystem::Kick(w.registry, w.eye, 10.0f, 0.0f));
    CHECK(PlayerAimSystem::Direction(w.registry, w.eye, direction));
    CHECK(sameBits(direction, PlayerAim::Forward(w.aim().yaw + recoil.yaw, PlayerAim::PitchLimit(w.aim().pitchLimit))));
    CHECK(w.camera().pitch < 89.1f);
    glm::vec3 untouched(1.0f, 2.0f, 3.0f);
    CHECK(!PlayerAimSystem::Direction(w.registry, entt::null, untouched) && untouched == glm::vec3(1.0f, 2.0f, 3.0f));
}

static void testAnAuthoredPatternKicksShotByShot() {
    AimWorld w;
    CHECK(!PlayerAimSystem::Fire(w.registry, w.eye));   // no RecoilComponent
    auto& recoil = w.registry.emplace<RecoilComponent>(w.eye);
    recoil.recovery = 0.0f;   // the offset stays, so the sums are exact
    recoil.resetTicks = 3;
    CHECK(!PlayerAimSystem::Fire(w.registry, w.eye));   // no pattern
    CHECK(recoil.shots == 0u && recoil.pitch == 0.0f);
    recoil.pattern = {{0.0f, 0.01f}, {-0.02f, 0.03f}, {0.04f, 0.005f}};   // right, up
    const auto at = [&](float yaw, float pitch, uint32_t shots) {
        CHECK_MSG(std::fabs(recoil.yaw - yaw) < 1e-6f && std::fabs(recoil.pitch - pitch) < 1e-6f && recoil.shots == shots,
                  std::to_string(recoil.yaw) + " " + std::to_string(recoil.pitch) + " " + std::to_string(recoil.shots));
    };
    CHECK(PlayerAimSystem::Fire(w.registry, w.eye));
    at(0.0f, 0.01f, 1u);
    CHECK(PlayerAimSystem::Fire(w.registry, w.eye));
    at(-0.02f, 0.04f, 2u);
    CHECK(PlayerAimSystem::Fire(w.registry, w.eye));
    at(0.02f, 0.045f, 3u);
    CHECK(PlayerAimSystem::Fire(w.registry, w.eye));   // past the end, the last again
    at(0.06f, 0.05f, 4u);
    glm::vec3 direction(0.0f);
    CHECK(PlayerAimSystem::Direction(w.registry, w.eye, direction) && sameBits(direction, PlayerAim::Forward(w.aim().yaw + recoil.yaw, w.aim().pitch + recoil.pitch)));
    for (int tick = 0; tick < 3; ++tick) step(w.registry, glm::vec2(0.0f));
    CHECK(recoil.shots == 0u);                          // quiet long enough: the pattern starts over
    CHECK(PlayerAimSystem::Fire(w.registry, w.eye));
    at(0.06f, 0.06f, 1u);
    CHECK(PlayerAimSystem::Fire(w.registry, w.eye, 0.5f));   // half of the second
    at(0.05f, 0.075f, 2u);
    CHECK(!PlayerAimSystem::Fire(w.registry, w.eye, std::numeric_limits<float>::quiet_NaN()));
    at(0.05f, 0.075f, 2u);

    // The pattern is scene data, and absent without one.
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity eye = makeEye(registry);
    registry.emplace<PlayerAimComponent>(eye);
    registry.emplace<RecoilComponent>(eye);
    CHECK(SceneSerializer::SerializeSnapshot(registry).find("Pattern") == std::string::npos);
    registry.get<RecoilComponent>(eye).pattern = recoil.pattern;
    entt::registry back;
    EntityIds::Attach(back);
    CHECK(SceneSerializer::DeserializeFromString(back, SceneSerializer::SerializeSnapshot(registry)).ok);
    const entt::entity again = byTag(back, "Eye");
    CHECK(again != entt::null && back.all_of<RecoilComponent>(again));
    if (again != entt::null && back.all_of<RecoilComponent>(again)) CHECK(back.get<RecoilComponent>(again).pattern == recoil.pattern);
}

static void testTheSpreadComesFromTheSimulationStream() {
    const float half = 0.1f;
    AimWorld a;
    AimWorld b;
    AimWorld other;
    RandomService::Get(other.registry).Reseed(5);
    std::vector<glm::vec3> fromA, fromB, fromOther;
    for (int i = 0; i < 20; ++i) {
        glm::vec3 d(0.0f);
        CHECK(PlayerAimSystem::Spread(a.registry, a.eye, half, d));
        fromA.push_back(d);
        CHECK(PlayerAimSystem::Spread(b.registry, b.eye, half, d));
        fromB.push_back(d);
        CHECK(PlayerAimSystem::Spread(other.registry, other.eye, half, d));
        fromOther.push_back(d);
    }
    glm::vec3 aimed(0.0f);
    PlayerAimSystem::Direction(a.registry, a.eye, aimed);
    bool inside = true, same = true, differsFromOther = false, moves = false;
    for (size_t i = 0; i < fromA.size(); ++i) {
        inside = inside && angleBetween(aimed, fromA[i]) <= static_cast<double>(half) + 1e-6;
        same = same && sameBits(fromA[i], fromB[i]);
        differsFromOther = differsFromOther || !sameBits(fromA[i], fromOther[i]);
        moves = moves || !sameBits(fromA[i], fromA[0]);
    }
    CHECK(inside);
    CHECK(same);
    CHECK(moves);
    CHECK_MSG(differsFromOther, "control: another run seed gives other directions");

    // Two draws whatever the angle, so what the angle is does not move the stream: after a shot of no spread, the next is the
    // same as after a shot of some.
    AimWorld still;
    AimWorld wide;
    glm::vec3 first(0.0f), second(0.0f), third(0.0f);
    PlayerAimSystem::Spread(still.registry, still.eye, 0.0f, first);
    PlayerAimSystem::Spread(still.registry, still.eye, half, second);
    PlayerAimSystem::Spread(wide.registry, wide.eye, half, first);
    PlayerAimSystem::Spread(wide.registry, wide.eye, half, third);
    CHECK(sameBits(second, third));

    AimWorld bare;
    bare.registry.remove<PlayerAimComponent>(bare.eye);
    glm::vec3 untouched(1.0f, 2.0f, 3.0f);
    CHECK(!PlayerAimSystem::Spread(bare.registry, bare.eye, half, untouched) && untouched == glm::vec3(1.0f, 2.0f, 3.0f));
}

// ---- the camera feel (presentation only) ---------------------------------------------------------------------------------------

bool sameCamera(const CameraComponent& a, const CameraComponent& b) {
    return sameBits(a.position, b.position) && sameBits(a.front, b.front) && sameBits(a.right, b.right) && sameBits(a.up, b.up) &&
           bits(a.fov) == bits(b.fov) && bits(a.yaw) == bits(b.yaw) && bits(a.pitch) == bits(b.pitch) && bits(a.orthoHeight) == bits(b.orthoHeight);
}

struct FeelWorld {
    entt::registry registry;
    entt::entity eye{entt::null};
    CameraComponent source;
    FeelWorld() {
        EntityIds::Attach(registry);
        eye = makeEye(registry);
        auto& clock = registry.ctx().emplace<SimulationClock>();
        clock.tick = 10;
        clock.alpha = 0.3f;
        source.yaw = 17.0f;
        source.pitch = 3.0f;
        source.updateCameraVectors();
        source.fov = 71.0f;
        source.position = glm::vec3(1.25f, 2.5f, -3.75f);
        registry.get<CameraComponent>(eye) = source;
    }
    SimulationClock& clock() { return registry.ctx().get<SimulationClock>(); }
    CameraFeelComponent& feel() { return registry.get<CameraFeelComponent>(eye); }
    CameraComponent drawn() { return CameraPresentation::Make(registry, eye, source, 640, 360); }
    CameraComponent picking() { return CameraPresentation::PickingCamera(registry, eye, source, 640, 360); }
    // One tick: the game says `walk`, then the feel is stepped.
    void tick(float walk = 0.0f) {
        ++clock().tick;
        if (walk > 0.0f) CameraFeelSystem::Walk(registry, eye, walk);
        CameraFeelSystem::Step(registry, kTick);
    }
};

static void testAFeelAtRestDrawsTheSameCamera() {
    FeelWorld w;
    CHECK(sameCamera(w.drawn(), w.source));
    CHECK(!CameraFeelSystem::AddTrauma(w.registry, w.eye, 0.5f));   // no component yet
    CHECK(!CameraFeelSystem::AddFovKick(w.registry, w.eye, 5.0f));
    CHECK(!CameraFeelSystem::Walk(w.registry, w.eye, 1.0f));
    w.registry.emplace<CameraFeelComponent>(w.eye);
    w.tick();
    CHECK(sameCamera(w.drawn(), w.source));
    CHECK(sameCamera(w.picking(), w.source));
    CameraComponent copy = w.source;
    CHECK(!CameraFeelSystem::Present(w.registry, w.eye, copy, true));
    // CONTROL: a camera with trauma is not the same one.
    CHECK(CameraFeelSystem::AddTrauma(w.registry, w.eye, 0.8f));
    CHECK(!sameCamera(w.drawn(), w.source));
}

static void testTheShakeTurnsThePictureAndDiesAway() {
    FeelWorld w;
    w.registry.emplace<CameraFeelComponent>(w.eye);
    CHECK(CameraFeelSystem::AddTrauma(w.registry, w.eye, 1.0f));
    const float limit = w.feel().shakeMaxAngle * 1.4143f + 1e-4f;
    float widest = 0.0f;
    bool orthonormal = true, onlyTurns = true;
    for (int i = 0; i < 40; ++i) {
        w.clock().tick = 100 + static_cast<uint64_t>(i);
        const CameraComponent drawn = w.drawn();
        const float turn = static_cast<float>(angleBetween(w.source.front, drawn.front));
        widest = std::max(widest, turn);
        orthonormal = orthonormal && std::fabs(glm::length(drawn.front) - 1.0f) < 1e-5f && std::fabs(glm::length(drawn.right) - 1.0f) < 1e-5f &&
                      std::fabs(glm::length(drawn.up) - 1.0f) < 1e-5f && std::fabs(glm::dot(drawn.front, drawn.right)) < 1e-5f &&
                      std::fabs(glm::dot(drawn.front, drawn.up)) < 1e-5f;
        onlyTurns = onlyTurns && sameBits(drawn.position, w.source.position) && bits(drawn.fov) == bits(w.source.fov);
        CHECK(turn <= limit);
        CHECK(sameCamera(w.picking(), w.source));   // picking goes through the camera without the shake
    }
    CHECK_MSG(widest > 0.01f, "it shakes: " + std::to_string(widest));
    CHECK(orthonormal);
    CHECK(onlyTurns);
    // The same tick and alpha draw the same bits; another alpha draws others (smooth between ticks).
    w.clock().tick = 120;
    w.clock().alpha = 0.25f;
    const CameraComponent a = w.drawn();
    CHECK(sameCamera(a, w.drawn()));
    w.clock().alpha = 0.75f;
    CHECK(!sameCamera(a, w.drawn()));
    // Two seconds of 1.5 a second is past all the trauma there can be.
    for (int i = 0; i < 60; ++i) w.tick();
    CHECK(w.feel().trauma == 0.0f);
    CHECK(sameCamera(w.drawn(), w.source));
}

static void testTheFieldOfViewKickSpringsBack() {
    FeelWorld w;
    w.registry.emplace<CameraFeelComponent>(w.eye);
    CHECK(CameraFeelSystem::AddFovKick(w.registry, w.eye, 6.0f));
    CHECK(bits(w.drawn().fov) == bits(w.source.fov + 6.0f));
    CHECK(sameBits(w.drawn().front, w.source.front) && sameBits(w.drawn().position, w.source.position));
    CHECK(bits(w.picking().fov) == bits(w.source.fov + 6.0f));

    // A tick, and a frame between the two: from where the tick started to where it ended.
    w.tick();
    const float current = w.feel().fovKick;
    CHECK(current < 6.0f && current > 0.0f);
    w.clock().alpha = 0.0f;
    CHECK(std::fabs(w.drawn().fov - (w.source.fov + 6.0f)) < 1e-4f);
    w.clock().alpha = 1.0f;
    CHECK(std::fabs(w.drawn().fov - (w.source.fov + current)) < 1e-4f);
    w.clock().alpha = 0.5f;
    CHECK(std::fabs(w.drawn().fov - (w.source.fov + 0.5f * (6.0f + current))) < 1e-4f);
    for (int i = 0; i < 180; ++i) w.tick();
    CHECK(w.feel().fovKick == 0.0f);
    CHECK(sameCamera(w.drawn(), w.source));
}

static void testTheViewBobFollowsTheWalk() {
    FeelWorld w;
    w.registry.emplace<CameraFeelComponent>(w.eye);
    for (int i = 0; i < 30; ++i) w.tick(0.0f);
    CHECK(sameCamera(w.drawn(), w.source));   // CONTROL: standing still never moves it

    float highest = 0.0f, widest = 0.0f;
    bool inside = true, onlyMoves = true;
    w.clock().alpha = 0.6f;
    for (int i = 0; i < 90; ++i) {
        w.tick(4.0f * kTick);   // four units a second
        const CameraComponent drawn = w.drawn();
        const glm::vec3 offset = drawn.position - w.source.position;
        const float side = glm::dot(offset, w.source.right);
        const float rise = offset.y - side * w.source.right.y;
        highest = std::max(highest, std::fabs(rise));
        widest = std::max(widest, std::fabs(side));
        inside = inside && std::fabs(rise) <= w.feel().bobHeight + 1e-5f && std::fabs(side) <= w.feel().bobWidth + 1e-5f;
        onlyMoves = onlyMoves && sameBits(drawn.front, w.source.front) && bits(drawn.fov) == bits(w.source.fov);
        CHECK(sameBits(w.picking().position, drawn.position));
    }
    CHECK(inside);
    CHECK(onlyMoves);
    CHECK_MSG(highest > 0.8f * w.feel().bobHeight, "it bobs: " + std::to_string(highest));
    CHECK_MSG(widest > 0.8f * w.feel().bobWidth, "it sways: " + std::to_string(widest));
    CHECK(w.feel().bobAmount == 1.0f);
    for (int i = 0; i < 60; ++i) w.tick();
    CHECK(w.feel().bobAmount == 0.0f);
    CHECK(sameCamera(w.drawn(), w.source));
}

static void testTheFeelIsInNoHashAndStopsWithItsEntity() {
    FeelWorld w;
    const uint64_t without = StateHash::Compute(w.registry);
    w.registry.emplace<CameraFeelComponent>(w.eye);
    CameraFeelSystem::AddTrauma(w.registry, w.eye, 0.5f);
    CameraFeelSystem::AddFovKick(w.registry, w.eye, 3.0f);
    w.tick(1.0f);
    CHECK(StateHash::Compute(w.registry) == without);

    Activation::SetActive(w.registry, w.eye, false);
    const float trauma = w.feel().trauma;
    w.tick();
    CHECK(bits(w.feel().trauma) == bits(trauma));
    Activation::SetActive(w.registry, w.eye, true);
    w.tick();
    CHECK(w.feel().trauma < trauma);
    const float kept = w.feel().trauma;
    CameraFeelSystem::Step(w.registry, 0.0f);
    CHECK(bits(w.feel().trauma) == bits(kept));
    // A number that is not finite is refused.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!CameraFeelSystem::AddTrauma(w.registry, w.eye, nan));
    CHECK(!CameraFeelSystem::AddFovKick(w.registry, w.eye, nan));
    CHECK(!CameraFeelSystem::Walk(w.registry, w.eye, nan));
}

static void testTheFeelRoundTripsAScene() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity eye = makeEye(registry);
    CameraFeelComponent feel;
    feel.shakeMaxAngle = 0.11f;
    feel.shakeFrequency = 9.5f;
    feel.shakeSeed = 4000000001u;
    feel.traumaDecay = 0.75f;
    feel.fovRecovery = 3.5f;
    feel.bobHeight = 0.08f;
    feel.bobWidth = 0.02f;
    feel.bobStride = 2.25f;
    feel.bobFade = 4.5f;
    feel.trauma = 0.9f;   // running: not written
    registry.emplace<CameraFeelComponent>(eye, feel);
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    entt::registry back;
    EntityIds::Attach(back);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
    CHECK_MSG(loaded.ok, loaded.message);
    const auto* read = back.try_get<CameraFeelComponent>(byTag(back, "Eye"));
    CHECK(read != nullptr);
    if (read == nullptr) return;
    CHECK(bits(read->shakeMaxAngle) == bits(0.11f) && bits(read->shakeFrequency) == bits(9.5f) && read->shakeSeed == 4000000001u);
    CHECK(bits(read->traumaDecay) == bits(0.75f) && bits(read->fovRecovery) == bits(3.5f) && bits(read->bobHeight) == bits(0.08f));
    CHECK(bits(read->bobWidth) == bits(0.02f) && bits(read->bobStride) == bits(2.25f) && bits(read->bobFade) == bits(4.5f));
    CHECK(read->trauma == 0.0f);
    entt::registry plain;
    EntityIds::Attach(plain);
    makeEye(plain);
    CHECK(SceneSerializer::SerializeSnapshot(plain).find("CameraFeel") == std::string::npos);
}

static void testTheBobIsSnappedWithA2DRig() {
    FeelWorld w;
    w.source.projection = CameraComponent::Projection::Orthographic;
    w.source.orthoHeight = 10.0f;
    w.source.yaw = -90.0f;
    w.source.pitch = 0.0f;
    w.source.updateCameraVectors();
    w.source.position = glm::vec3(0.0f, 0.0f, 10.0f);
    w.registry.get<CameraComponent>(w.eye) = w.source;
    auto& rig = w.registry.emplace<CameraFollowComponent>(w.eye);
    rig.pixelSnap = true;
    auto& feel = w.registry.emplace<CameraFeelComponent>(w.eye);
    feel.bobHeight = 0.33f;
    const float texel = 10.0f / 100.0f;
    bool onTheGrid = true, moved = false, offWithout = false;
    for (int i = 0; i < 60; ++i) {
        w.tick(4.0f * kTick);
        const float y = CameraPresentation::Make(w.registry, w.eye, w.source, 160, 100).position.y / texel;
        onTheGrid = onTheGrid && std::fabs(y - std::round(y)) < 1e-4f;
        moved = moved || std::fabs(y) > 0.5f;
        w.registry.get<CameraFollowComponent>(w.eye).pixelSnap = false;
        const float free = CameraPresentation::Make(w.registry, w.eye, w.source, 160, 100).position.y / texel;
        offWithout = offWithout || std::fabs(free - std::round(free)) > 1e-2f;
        w.registry.get<CameraFollowComponent>(w.eye).pixelSnap = true;
    }
    CHECK(onTheGrid);
    CHECK(moved);
    CHECK_MSG(offWithout, "control: without the snap the bob is between pixels");
}

// ---- a shooter's tick, recorded, replayed and checkpointed ----------------------------------------------------------------------

// What a first-person game's layer does on the tick. Everything it keeps is in the registry (a restore replaces the world under it), so it looks the
// camera up and reads the clock each tick.
class ShooterLayer final : public EngineLayer {
public:
    ShooterLayer(bool feel, std::vector<glm::vec3>* shots) : m_feel(feel), m_shots(shots) {}
    const char* Name() const override { return "Shooter"; }

    void OnAttach(entt::registry& registry) override {
        const entt::entity camera = FindPrimaryCamera(registry);
        CHECK(camera != entt::null);
        if (camera == entt::null) return;
        PlayerAimSystem::Attach(registry, camera);
        static_cast<void>(registry.get_or_emplace<RecoilComponent>(camera));
        if (m_feel) static_cast<void>(registry.get_or_emplace<CameraFeelComponent>(camera));
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        const entt::entity camera = FindPrimaryCamera(registry);
        if (camera == entt::null) return;
        if (!m_feel) registry.remove<CameraFeelComponent>(camera);   // a restored scene may have carried one
        const uint64_t tick = registry.ctx().get<SimulationClock>().tick;
        if (tick % 10 == 3) {   // a shot
            PlayerAimSystem::Kick(registry, camera, 0.02f, tick % 20 == 3 ? 0.006f : -0.004f);
            glm::vec3 direction(0.0f);
            CHECK(PlayerAimSystem::Spread(registry, camera, 0.05f, direction));
            if (m_shots != nullptr) m_shots->push_back(direction);
            CameraFeelSystem::AddTrauma(registry, camera, 0.4f);
            CameraFeelSystem::AddFovKick(registry, camera, 2.0f);
        }
        PlayerAimSystem::Update(registry, dt);
        CameraFeelSystem::Walk(registry, camera, 3.0f * dt);
        CameraFeelSystem::Step(registry, dt);
    }

private:
    bool m_feel;
    std::vector<glm::vec3>* m_shots;
};

// A tick's input made up from the scene's own tick number and written down as a recording writes one, with the checkpoints a recording takes (before the
// tick runs, every sixtieth). RecordingSession will not take a provider and record too, so the test keeps the file itself.
class ScriptedMouse final : public TickInputProvider {
public:
    explicit ScriptedMouse(InputRecording* out) : m_out(out) {}
    bool BeginTick(entt::registry& registry, uint64_t runTick) override {
        const uint64_t tick = registry.ctx().get<SimulationClock>().tick;
        Input::TickInput input;
        input.mouseDelta = glm::vec2(static_cast<float>((tick * 7u) % 11u) - 5.0f, static_cast<float>((tick * 3u) % 5u) - 2.0f);
        input.axes = {{"LookX", tick % 40u < 20u ? 0.5f : -0.25f}, {"LookY", 0.125f}};
        if (m_out != nullptr) {
            if (runTick % InputRecording::kDefaultCheckpointInterval == 0) m_out->checkpoints.push_back(ReplayCheckpoint{runTick, StateHash::Compute(registry)});
            m_out->ticks.push_back(input);
        }
        FeedTick(registry, input);
        return true;
    }
    const char* Kind() const override { return "scripted"; }

private:
    InputRecording* m_out;
};

constexpr int kShooterFrames = 150;

static void testAReplayReproducesTheShooterWithTheFeelOnOrOff() {
    const fs::path folder = scratch("replay");
    const std::string file = (folder / "shooter.replay").string();
    InputRecording recording;
    recording.scenePath = kMainScene;
    recording.fixedDelta = 1.0f / 60.0f;

    // The run that is recorded, with the feel on.
    std::vector<glm::vec3> liveShots;
    uint64_t liveHash = 0;
    float liveYaw = 0.0f;
    restProcess();
    {
        SimulationHost host(headlessOptions());
        host.PushLayer(std::make_unique<ShooterLayer>(true, &liveShots));
        CHECK(host.Session().SetInputProvider(std::make_unique<ScriptedMouse>(&recording)));
        host.RunFrames(kShooterFrames);
        liveHash = host.Hash();
        recording.checkpoints.push_back(ReplayCheckpoint{recording.ticks.size(), liveHash});
        const entt::entity camera = FindPrimaryCamera(host.Registry());
        CHECK(camera != entt::null);
        liveYaw = host.Registry().get<PlayerAimComponent>(camera).yaw;
        // The feel is on: the drawn camera is not the one the game aims through.
        const CameraComponent source = host.Registry().get<CameraComponent>(camera);
        CHECK(!sameCamera(CameraPresentation::Make(host.Registry(), camera, source, 640, 360), source));
    }
    CHECK(static_cast<int>(recording.ticks.size()) == kShooterFrames);
    CHECK(liveShots.size() == 15u);
    CHECK(std::fabs(liveYaw - PlayerAimComponent{}.yaw) > 0.05f);   // the input turned it
    std::string error;
    CHECK_MSG(InputRecording::Save(recording, file, error), error);

    // Replayed, with the feel off and with it on: the same run.
    for (const bool feel : {false, true}) {
        restProcess();
        std::vector<glm::vec3> shots;
        LaunchOptions options = headlessOptions();
        options.replayPath = file;
        SimulationHost host(options);
        host.PushLayer(std::make_unique<ShooterLayer>(feel, &shots));
        host.RunFrames(kShooterFrames);
        std::ostringstream out;
        host.Finish(out);
        CHECK_MSG(!host.Session().Diverged(), "feel " + std::to_string(feel) + " diverged at " + std::to_string(host.Session().DivergedAtTick()));
        CHECK_MSG(out.str().find("Replay reproduced 150 of 150") != std::string::npos, out.str());
        CHECK(host.Hash() == liveHash);
        CHECK(shots.size() == liveShots.size());
        bool same = shots.size() == liveShots.size();
        for (size_t i = 0; same && i < shots.size(); ++i) same = sameBits(shots[i], liveShots[i]);
        CHECK(same);
    }

    // CONTROL: one pixel of movement different in one tick is another run.
    InputRecording nudged = recording;
    nudged.ticks[40].mouseDelta.x += 1.0f;
    const std::string other = (folder / "nudged.replay").string();
    CHECK_MSG(InputRecording::Save(nudged, other, error), error);
    restProcess();
    {
        LaunchOptions options = headlessOptions();
        options.replayPath = other;
        SimulationHost host(options);
        host.PushLayer(std::make_unique<ShooterLayer>(true, nullptr));
        host.RunFrames(kShooterFrames);
        CHECK(host.Session().Diverged());
        CHECK(host.Session().DivergedAtTick() == 60u);
    }
    restProcess();
}

// A restored slot's camera is the one that was saved, its vectors too and not only its degrees: a game may aim through them before the next Update turns the aim.
static void testARestoredCameraHasTheVectorsItWasSavedWith() {
    int looked = 0;
    int different = 0;
    for (int i = 0; i < 200; ++i) {
        AimWorld w;
        w.registry.emplace<RecoilComponent>(w.eye);
        w.registry.ctx().emplace<RuntimeState::DriverHooks>(
            RuntimeState::DriverHooks{[]() { return RuntimeState::DriverState{}; }, []() { return false; }});
        w.aim().yaw = -kPi;
        PlayerAimSystem::Look(w.aim(), 0.031f * static_cast<float>(i), -1.0f + 0.0101f * static_cast<float>(i));
        CHECK(PlayerAimSystem::Kick(w.registry, w.eye, 0.0137f, -0.0071f));   // mirrors the camera

        std::string why;
        const std::string text = RuntimeState::Capture(w.registry, why);
        Json::Value block;
        Json::Value snapshot;
        std::string error;
        CHECK_MSG(!text.empty(), why);
        if (text.empty() || !Json::Parse(text, block, error) || !Json::Parse(SceneSerializer::SerializeSnapshot(w.registry), snapshot, error)) continue;
        const auto parsed = RuntimeState::Parse(block, snapshot, why);
        CHECK_MSG(parsed != nullptr, why);
        if (parsed == nullptr) continue;
        entt::registry back;
        EntityIds::Attach(back);
        const SerializationResult loaded = SceneSerializer::DeserializeSnapshot(back, snapshot, true, "slot", parsed.get());
        CHECK_MSG(loaded.ok, loaded.message);
        RuntimeState::ApplyRegistry(back, *parsed);
        const entt::entity eye = byTag(back, "Eye");
        const auto* camera = eye != entt::null ? back.try_get<CameraComponent>(eye) : nullptr;
        CHECK(camera != nullptr);
        if (camera == nullptr) continue;
        ++looked;
        const CameraComponent& saved = w.camera();
        if (!sameBits(camera->front, saved.front) || !sameBits(camera->right, saved.right) || !sameBits(camera->up, saved.up) ||
            bits(camera->yaw) != bits(saved.yaw) || bits(camera->pitch) != bits(saved.pitch)) {
            ++different;
        }
    }
    CHECK_EQ(looked, 200);
    CHECK_MSG(different == 0, std::to_string(different) + " of 200 restored cameras differ");
}

static void testARuntimeSlotResumesTheShooter() {
    const fs::path folder = scratch("resume");
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "shooter";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;
    constexpr int kSaveAt = 37;   // between two shots, the recoil still returning
    constexpr int kMore = 40;

    std::vector<uint64_t> original;
    restProcess();
    {
        SimulationHost host(headlessOptions());
        host.PushLayer(std::make_unique<ShooterLayer>(true, nullptr));
        CHECK(host.Session().SetInputProvider(std::make_unique<ScriptedMouse>(nullptr)));
        host.RunFrames(kSaveAt);
        const auto& recoil = host.Registry().get<RecoilComponent>(FindPrimaryCamera(host.Registry()));
        CHECK(recoil.pitch > 0.0f && recoil.pitchVelocity != 0.0f && recoil.shots > 0u);
        const sg::WriteResult written = sg::Write(folder, "shooter", host.Registry(), write);
        CHECK_MSG(written.ok, written.error);
        original.push_back(host.Hash());
        for (int i = 0; i < kMore; ++i) {
            host.RunFrames(1);
            original.push_back(host.Hash());
        }
    }
    // `nudge` is the control: a restored run whose aim is a hair off must not pass for the original.
    const auto resumed = [&](float nudge) {
        std::vector<uint64_t> trail;
        restProcess();
        {
            SimulationHost host(headlessOptions());
            host.PushLayer(std::make_unique<ShooterLayer>(true, nullptr));
            CHECK(host.Session().SetInputProvider(std::make_unique<ScriptedMouse>(nullptr)));
            const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "shooter", read);
            CHECK_MSG(restored.queued, restored.error);
            host.RunFrames(1);
            host.Registry().get<PlayerAimComponent>(FindPrimaryCamera(host.Registry())).yaw += nudge;
            trail.push_back(host.Hash());
            for (int i = 0; i < kMore; ++i) {
                host.RunFrames(1);
                trail.push_back(host.Hash());
            }
        }
        restProcess();
        return trail;
    };
    CHECK(resumed(0.0f) == original);
    CHECK(resumed(1.0e-4f) != original);
}

// ---- a script aims (14.19) -----------------------------------------------------------------------------------------------------------

// Two worlds that start alike, one driven through the ABI and one through C++: what a script does is what the game's C++ would do.
static void testAScriptAimsAsTheCppDoes() {
    AimWorld a;
    AimWorld b;
    for (AimWorld* w : {&a, &b}) {
        auto& recoil = w->registry.emplace<RecoilComponent>(w->eye);
        recoil.recovery = 0.0f;
        recoil.pattern = {{0.01f, 0.02f}, {-0.02f, 0.03f}};   // right, up
    }
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(a.registry);
    const SupersonicScriptAim& aim = blocks.aim;
    const SupersonicEntity eye = ScriptEngine::TokenOf(a.registry, a.eye);

    float yaw = 9.0f;
    float pitch = 9.0f;
    CHECK_EQ(aim.angles(aim.opaque, eye, &yaw, &pitch), 1);
    CHECK(bits(yaw) == bits(a.aim().yaw) && bits(pitch) == bits(a.aim().pitch));
    CHECK_EQ(aim.angles(aim.opaque, eye, nullptr, nullptr), 1);
    pitch = 9.0f;
    CHECK_EQ(aim.angles(aim.opaque, eye, nullptr, &pitch), 1);
    CHECK(bits(pitch) == bits(a.aim().pitch));

    CHECK_EQ(aim.look(aim.opaque, eye, 0.25f, 0.1f), 1);
    PlayerAimSystem::Look(b.aim(), 0.25f, 0.1f);
    PlayerAimSystem::MirrorCamera(b.registry, b.eye);
    CHECK(bits(a.aim().yaw) == bits(b.aim().yaw) && bits(a.aim().pitch) == bits(b.aim().pitch));
    CHECK_MSG(bits(a.camera().yaw) == bits(b.camera().yaw) && sameBits(a.camera().front, b.camera().front), "the camera is moved with it");

    CHECK_EQ(aim.kick(aim.opaque, eye, 0.05f, -0.01f), 1);
    CHECK(PlayerAimSystem::Kick(b.registry, b.eye, 0.05f, -0.01f));
    CHECK_EQ(aim.fire(aim.opaque, eye, 1.0f), 1);
    CHECK(PlayerAimSystem::Fire(b.registry, b.eye, 1.0f));
    CHECK_EQ(aim.fire(aim.opaque, eye, 0.5f), 1);
    CHECK(PlayerAimSystem::Fire(b.registry, b.eye, 0.5f));
    const auto& left = a.registry.get<RecoilComponent>(a.eye);
    const auto& right = b.registry.get<RecoilComponent>(b.eye);
    CHECK(bits(left.pitch) == bits(right.pitch) && bits(left.yaw) == bits(right.yaw) && left.shots == right.shots && left.shots == 3u);

    float out[3] = {9.0f, 9.0f, 9.0f};
    glm::vec3 expected(0.0f);
    CHECK_EQ(aim.direction(aim.opaque, eye, out), 1);
    CHECK(PlayerAimSystem::Direction(b.registry, b.eye, expected));
    CHECK(sameBits(glm::vec3(out[0], out[1], out[2]), expected));
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ(aim.spread(aim.opaque, eye, 0.1f, out), 1);
        CHECK(PlayerAimSystem::Spread(b.registry, b.eye, 0.1f, expected));
        CHECK_MSG(sameBits(glm::vec3(out[0], out[1], out[2]), expected), "shot " + std::to_string(i) + " of the same stream");
    }
    CHECK_EQ(StateHash::Compute(a.registry), StateHash::Compute(b.registry));

    // A number that is not finite refuses the whole call and changes nothing, the stream included.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const uint64_t before = StateHash::Compute(a.registry);
    CHECK_EQ(aim.look(aim.opaque, eye, nan, 0.1f), 0);
    CHECK_EQ(aim.look(aim.opaque, eye, 0.1f, inf), 0);
    CHECK_EQ(aim.kick(aim.opaque, eye, nan, 0.1f), 0);
    CHECK_EQ(aim.kick(aim.opaque, eye, 0.1f, inf), 0);
    CHECK_EQ(aim.fire(aim.opaque, eye, nan), 0);
    CHECK_EQ(aim.fire(aim.opaque, eye, inf), 0);
    out[0] = out[1] = out[2] = 9.0f;
    CHECK_EQ(aim.spread(aim.opaque, eye, nan, out), 0);
    CHECK_EQ(aim.spread(aim.opaque, eye, inf, out), 0);
    CHECK(out[0] == 9.0f && out[1] == 9.0f && out[2] == 9.0f);
    CHECK_EQ(aim.spread(aim.opaque, eye, 0.1f, nullptr), 0);
    CHECK_EQ(aim.direction(aim.opaque, eye, nullptr), 0);
    CHECK_EQ(StateHash::Compute(a.registry), before);

    // Without a RecoilComponent nothing kicks; without an aim nothing answers.
    AimWorld bare;
    const ScriptEngine::Blocks plain = ScriptEngine::MakeBlocks(bare.registry);
    const SupersonicEntity other = ScriptEngine::TokenOf(bare.registry, bare.eye);
    CHECK_EQ(plain.aim.kick(plain.aim.opaque, other, 0.1f, 0.0f), 0);
    CHECK_EQ(plain.aim.fire(plain.aim.opaque, other, 1.0f), 0);
    CHECK_EQ(plain.aim.direction(plain.aim.opaque, other, out), 1);
    bare.registry.remove<PlayerAimComponent>(bare.eye);
    out[0] = 9.0f;
    CHECK_EQ(plain.aim.angles(plain.aim.opaque, other, &yaw, &pitch), 0);
    CHECK_EQ(plain.aim.look(plain.aim.opaque, other, 0.1f, 0.0f), 0);
    CHECK_EQ(plain.aim.direction(plain.aim.opaque, other, out), 0);
    CHECK_EQ(plain.aim.spread(plain.aim.opaque, other, 0.1f, out), 0);
    CHECK(out[0] == 9.0f);

    // A switched-off entity is not refused, as in C++.
    AimWorld off;
    const ScriptEngine::Blocks switched = ScriptEngine::MakeBlocks(off.registry);
    const SupersonicEntity gone = ScriptEngine::TokenOf(off.registry, off.eye);
    Activation::SetActive(off.registry, off.eye, false);
    CHECK_EQ(switched.aim.look(switched.aim.opaque, gone, 0.1f, 0.0f), 1);
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("playeraim");
    testAScriptAimsAsTheCppDoes();
    testTheForwardTableIsReproducedBitForBit();
    testForwardIsTheCamerasConvention();
    testTheSpreadTableIsReproducedBitForBit();
    testSpreadStaysInItsCone();
    testTheSpringTableIsReproducedBitForBit();
    testTheSpringFollowsTheClosedForm();
    testWrappingAndTheLimit();
    testTheComponentsRoundTripAScene();
    testTheHashSeesTheAimAndTheRecoil();
    testARuntimeSlotBringsTheAimAndTheRecoilBack();
    testTheTickTurnsTheAimByTheMouseAndTheAxes();
    testAddingAnAimDoesNotTurnTheView();
    testATickTakesTheFramesMovementOnce();
    testWhatDoesNotTurn();
    testAKickIsAnOffsetThatSpringsBack();
    testAnAuthoredPatternKicksShotByShot();
    testTheSpreadComesFromTheSimulationStream();
    testAFeelAtRestDrawsTheSameCamera();
    testTheShakeTurnsThePictureAndDiesAway();
    testTheFieldOfViewKickSpringsBack();
    testTheViewBobFollowsTheWalk();
    testTheFeelIsInNoHashAndStopsWithItsEntity();
    testTheFeelRoundTripsAScene();
    testTheBobIsSnappedWithA2DRig();
    testAReplayReproducesTheShooterWithTheFeelOnOrOff();
    testARestoredCameraHasTheVectorsItWasSavedWith();
    testARuntimeSlotResumesTheShooter();
}

TEST_MAIN("test_playeraim", 60)
