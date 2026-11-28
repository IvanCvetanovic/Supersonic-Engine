#pragma once

// A real Vulkan device for the suites that need one.
//
// Most of this engine's suites are pure logic and run anywhere. The code that
// talks to a driver - uploads, registries, the pipeline cache - had none, and the
// hardening pass says so in as many words: fixes to it "were made from reading the
// code". This is the way in: a hidden window, an instance, a device and a command
// pool, built the way the app builds them.
//
// WHEN THE MACHINE HAS NO DEVICE it does not fail. Create() returns null, says why,
// and says it is the machine's doing; a suite built on it prints "SKIPPED: ..." and
// exits with code 77, which ctest lists as Skipped. A machine with no GPU and no
// display is the ordinary case (a CI runner, a container), and a suite that went red
// there would be switched off. It runs where there is something to run it on: a
// desktop, or a Linux machine with Mesa's lavapipe (a Vulkan device in software)
// under Xvfb - which is what CI's validation job already installs.
//
// WHEN THERE IS A DEVICE AND THE ENGINE FAILS TO USE IT, that is a failure, not a
// skip. Create() tells the two apart by stage: no display, no Vulkan loader or
// driver, no GPU the engine accepts are the machine; a failed vkCreateDevice or
// allocator, a missing queue family, a surface that will not make are the engine.
// Telling them apart matters because ctest reports Skipped with exit 0: were every
// exception a skip, a change that made device creation throw everywhere would turn
// this suite Skipped everywhere and nothing would go red. An exception it does not
// recognise is a failure. SUPERSONIC_REQUIRE_DEVICE (see StartDeviceSuite, below) makes
// the machine's own absence a failure too, for a machine that is meant to have a device.
//
// Not for md5s across drivers. Two different drivers disagree about the last bit of a
// filtered sample, so no suite compares a picture with a recorded one: what it checks
// is the engine's own behaviour - which id a refusal answers with, how many slots a
// replace leaves, whether an upload reads back. A suite that does look at pixels reads
// them through GpuHarness.hpp (one pass) or FrameHarness.hpp (a whole scene) and holds
// them against a CPU oracle with a stated tolerance, never against a value somebody
// recorded on one machine (test_gpupass is the first, and says why in its header).
//
// FOUR SWITCHES, all environment variables, all read by anything built on this header
// so that every device suite answers to them alike. Each is "set to anything but '' or
// '0'" (EnvironmentFlag below).
//
//   SUPERSONIC_REQUIRE_DEVICE      a machine that is MEANT to have a device: a missing one
//                                  is a failure, not a skip (see above).
//   SUPERSONIC_REQUIRE_VALIDATION  the suite fails unless the validation layers loaded
//                                  (CheckValidationRequirement). Without it the closing
//                                  "zero validation errors" check is vacuous in a build
//                                  with the layers off, and passes. tools/check.sh
//                                  validation sets it, in a tree built with them on.
//   SUPERSONIC_TEST_VULKAN_1_0     the instance is made as `--vulkan-1-0` makes it, so
//                                  that code written for a 1.0 loader runs against one.
//   SUPERSONIC_TEST_COMPACT_SCENE  the device chooses the compact scene set, as
//                                  `--compact-scene` does.
//   SUPERSONIC_TEST_DEBUG_LABELS   the instance asks for VK_EXT_debug_utils, as
//                                  `--debug-labels` does, with no validation layers
//                                  to want it (tools/check.sh device runs it).
//
// The last three change what the fixture builds, and a setting that did not take effect
// would leave a suite green while testing the default: StartDeviceSuite ends the run
// with a failure when the instance is not 1.0 after the first was set, the device
// did not choose the compact set after the second, or the instance has no debug utils
// after the third (SettingsProblem).

#include "TestHarness.hpp"
#include "platform/Window.hpp"
#include "renderer/VulkanContext.hpp"
#include "renderer/VulkanDevice.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <string>

namespace Supersonic::test {

// An environment variable set to anything but "" or "0". getenv is what MSVC calls
// unsafe (C4996, an error under /WX), and the engine reads the Windows environment
// wide for the same reason (see ExecutablePath.cpp), so the Windows branch asks the CRT
// for a copy. One reader for every switch in the list above: it used to live in
// test_device.cpp's anonymous namespace, for one variable.
inline bool EnvironmentFlag(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    size_t length = 0;
    const bool set = _dupenv_s(&value, &length, name) == 0 && value != nullptr && value[0] != '\0' &&
                     std::strcmp(value, "0") != 0;
    std::free(value);
    return set;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
#endif
}

inline bool DeviceIsRequired() { return EnvironmentFlag("SUPERSONIC_REQUIRE_DEVICE"); }
inline bool ValidationIsRequired() { return EnvironmentFlag("SUPERSONIC_REQUIRE_VALIDATION"); }

// True when the layers are loaded or nobody asked for them; else false, with `why` the
// reason a run that asked must FAIL. Call it after the fixture is made: the instance is
// what loads the layers. It says which of the two ways it went wrong, because the fix
// differs: a build compiled with the layers off (a Release tree leaves them to AUTO,
// which is Debug only) is rebuilt, and a machine without VK_LAYER_KHRONOS_validation
// installs it.
inline bool CheckValidationRequirement(std::string& why) {
    if (!ValidationIsRequired() || VulkanContext::ValidationLayersActive()) return true;
#if SUPERSONIC_ENABLE_VALIDATION
    why = "SUPERSONIC_REQUIRE_VALIDATION is set and the validation layers did not load: this build asks for "
          "them, so VK_LAYER_KHRONOS_validation is not installed or the loader cannot find it (install the "
          "Vulkan SDK or the validation layer package, or point VK_LAYER_PATH at its directory). "
          "Validation was NOT checked.";
#else
    why = "SUPERSONIC_REQUIRE_VALIDATION is set and the validation layers did not load: this build was "
          "compiled without them (SUPERSONIC_ENABLE_VALIDATION is off; a Release tree leaves it to AUTO, "
          "which is Debug only). Configure with -DSUPERSONIC_ENABLE_VALIDATION=ON (tools/check.sh "
          "validation builds that tree). Validation was NOT checked.";
#endif
    return false;
}

// The closing check of a device suite: no validation ERROR was reported while it ran.
// The layers' callback only COUNTS errors - it is the engine's own main that turns the
// count into an exit code, and a suite has none of that - so the suite asks. Zero in a
// build whose layers are not loaded, trivially, and the line says so instead of letting
// a green "0 errors" read as evidence.
inline void CheckValidationSilent() {
    if (!VulkanContext::ValidationLayersActive()) {
        std::printf("validation: not active (this check is vacuous)\n");
    } else {
        std::printf("validation: active, %u error(s) reported\n", VulkanContext::ValidationErrorCount());
    }
    CHECK_MSG(VulkanContext::ValidationErrorCount() == 0,
              "the validation layers reported " + std::to_string(VulkanContext::ValidationErrorCount()) +
                  " error(s) during the suite");
}

class DeviceFixture {
public:
    // What the environment asked of this fixture (SUPERSONIC_TEST_VULKAN_1_0 and
    // SUPERSONIC_TEST_COMPACT_SCENE), read once by Create.
    bool askedVulkanOneZero{false};
    bool askedCompactScene{false};
    // SUPERSONIC_TEST_DEBUG_LABELS: the instance asks for VK_EXT_debug_utils as `--debug-labels` does, without validation.
    bool askedDebugLabels{false};

    std::unique_ptr<Window> window;
    std::unique_ptr<VulkanContext> context;
    std::unique_ptr<VulkanDevice> device;
    vk::CommandPool pool{nullptr};

    // Null when the fixture could not be made, with `why` filled. `machine` is true
    // when it is the MACHINE that has nothing to run on (a skip) and false when a
    // device is there and the engine failed to use it (a failure); see above.
    static std::unique_ptr<DeviceFixture> Create(std::string& why, bool& machine) {
        std::unique_ptr<DeviceFixture> fixture(new DeviceFixture);
        machine = false;
        fixture->askedVulkanOneZero = EnvironmentFlag("SUPERSONIC_TEST_VULKAN_1_0");
        fixture->askedCompactScene = EnvironmentFlag("SUPERSONIC_TEST_COMPACT_SCENE");
        fixture->askedDebugLabels = EnvironmentFlag("SUPERSONIC_TEST_DEBUG_LABELS");

        // Stage 1: a window. Hidden, and small: it exists only to give the device a
        // surface to pick a queue family against. No display, or a platform that
        // cannot make one, is the machine.
        try {
            fixture->window = std::make_unique<Window>(64, 64, "supersonic-device-test", false);
        } catch (const std::exception& error) {
            why = std::string("no window: ") + error.what();
            machine = true;
            return nullptr;
        }

        // Stage 2: an instance. "No driver" is the machine; any other result (a missing
        // extension the engine asks for, a layer it cannot enable) is the engine.
        try {
            fixture->context = std::make_unique<VulkanContext>(fixture->window->GetRequiredExtensions(),
                                                               fixture->askedVulkanOneZero,
                                                               fixture->askedDebugLabels);
        } catch (const std::exception& error) {
            why = error.what();
            const std::string text = why;
            machine = text.find("ErrorIncompatibleDriver") != std::string::npos ||
                      text.find("ErrorInitializationFailed") != std::string::npos ||
                      // GLFW's own words when the loader finds no ICD at all.
                      text.find("no Vulkan loader or ICD is installed") != std::string::npos;
            return nullptr;
        }

        // Stage 3: the device. The two refusals the constructor makes when there is no
        // GPU, or none it can use, are the machine; everything else it throws (the
        // surface, vkCreateDevice, the allocator) is not.
        try {
            VulkanDeviceOptions options;
            options.compactSceneAsked = fixture->askedCompactScene;
            options.instanceHasDebugUtils = fixture->context->HasDebugUtils();
            fixture->device = std::make_unique<VulkanDevice>(fixture->context->GetInstance(),
                                                             fixture->context->GetApiVersion(),
                                                             *fixture->window, options);
        } catch (const std::exception& error) {
            why = error.what();
            const std::string text = why;
            machine = text.find("Failed to find GPUs with Vulkan support") != std::string::npos ||
                      text.find("Failed to find a suitable Vulkan physical GPU") != std::string::npos;
            return nullptr;
        }

        // Stage 4: a command pool. A device that cannot make one is the engine's.
        try {
            vk::CommandPoolCreateInfo info{};
            info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
            info.queueFamilyIndex = fixture->device->FindQueueFamilies().graphicsFamily.value();
            fixture->pool = fixture->device->GetDevice().createCommandPool(info);
        } catch (const std::exception& error) {
            why = std::string("the device was created but a command pool was not: ") + error.what();
            return nullptr;
        }
        return fixture;
    }

    // Empty when every setting that was asked for took effect, else which did not. A
    // setting that silently did nothing leaves the suite green while it tests the
    // default, which is the failure this exists to refuse.
    std::string SettingsProblem() const {
        if (askedVulkanOneZero && context->GetApiVersion() != VK_API_VERSION_1_0) {
            return "SUPERSONIC_TEST_VULKAN_1_0 is set and the instance was made for Vulkan " +
                   std::to_string(VK_API_VERSION_MAJOR(context->GetApiVersion())) + "." +
                   std::to_string(VK_API_VERSION_MINOR(context->GetApiVersion())) + ", not 1.0";
        }
        if (askedDebugLabels && !context->HasDebugUtils()) {
            return "SUPERSONIC_TEST_DEBUG_LABELS is set and the instance has no VK_EXT_debug_utils: the loader does not "
                   "offer it, or the request was not made";
        }
        if (askedCompactScene && !device->UsesCompactSceneSet()) {
            return "SUPERSONIC_TEST_COMPACT_SCENE is set and the device did not choose the compact scene set "
                   "(a GPU short of the compact set's four storage buffers is refused, not given the full one)";
        }
        return {};
    }

    // One line saying what this fixture is, for the log a failure is read from.
    std::string Describe() const {
        return std::string("instance Vulkan ") + std::to_string(VK_API_VERSION_MAJOR(context->GetApiVersion())) + "." +
               std::to_string(VK_API_VERSION_MINOR(context->GetApiVersion())) +
               (askedVulkanOneZero ? " (asked: 1.0)" : "") +
               (context->HasDebugUtils() ? (askedDebugLabels ? ", debug utils (asked)" : ", debug utils") : ", no debug utils") +
               (device->UsesCompactSceneSet() ? ", compact scene set" : ", full scene set") +
               (askedCompactScene ? " (asked)" : "") +
               (VulkanContext::ValidationLayersActive() ? ", validation layers active" : ", no validation layers");
    }

    ~DeviceFixture() {
        // The pool before the device that made it. The members then go in reverse
        // order of declaration: device, instance, window.
        if (pool && device) {
            device->GetDevice().waitIdle();
            device->FlushDeferredDestroys();
            device->GetDevice().destroyCommandPool(pool);
        }
    }

private:
    DeviceFixture() = default;
};

// The start of every device suite's main: a fixture, or the end of the process with the
// right verdict. Returns only with a fixture that is ready and was asked for nothing it
// did not get. The three outcomes of Create, and the two requirements, are decided HERE
// and nowhere else, so a suite cannot be written that gets one of them wrong:
//
//   a device is there and the engine failed to use it   -> FAILED, exit 1, whatever the
//       environment says. The message avoids the word ctest matches below, or it would
//       be reported Skipped anyway.
//   the machine has no device (or no window)            -> FAILED when
//       SUPERSONIC_REQUIRE_DEVICE is set (a machine that is MEANT to have one: the ICD
//       path, a package that did not install, and green by skipping would hide it);
//       otherwise "SKIPPED: <suite> needs a Vulkan device ..." and exit 77, the text and
//       the code ctest's SKIP_REGULAR_EXPRESSION and SKIP_RETURN_CODE honour: Skipped,
//       never green by default.
//   a setting asked for did not take effect             -> FAILED (SettingsProblem)
//   validation was required and the layers did not load -> FAILED (CheckValidationRequirement)
//
// _Exit, not return: nothing ran, and under LeakSanitizer a return runs the leak check
// over what a FAILED window creation left behind inside libX11 (GLFW's _glfwConnectX11
// leaks 12 KB when there is no display), which turned this Skipped into a failure in
// `tools/check.sh asan` on any machine without a screen.
inline std::unique_ptr<DeviceFixture> StartDeviceSuite(const char* suite) {
    ::test::noModalDialogs();
    std::string whyNot;
    bool machineHasNone = false;
    std::unique_ptr<DeviceFixture> fixture = DeviceFixture::Create(whyNot, machineHasNone);
    if (!fixture) {
        if (!machineHasNone) {
            std::printf("FAILED: %s could not set up a device the machine offers: %s\n", suite, whyNot.c_str());
            std::fflush(stdout);
            std::_Exit(1);
        }
        if (DeviceIsRequired()) {
            std::printf("FAILED: %s was required to run (SUPERSONIC_REQUIRE_DEVICE is set) and could not get a "
                        "Vulkan device and a window: %s\n", suite, whyNot.c_str());
            std::fflush(stdout);
            std::_Exit(1);
        }
        std::printf("SKIPPED: %s needs a Vulkan device and somewhere to open a window (%s)\n", suite, whyNot.c_str());
        std::fflush(stdout);
        std::_Exit(77);
    }

    const std::string problem = fixture->SettingsProblem();
    if (!problem.empty()) {
        std::printf("FAILED: %s: %s\n", suite, problem.c_str());
        std::fflush(stdout);
        std::_Exit(1);
    }
    std::string validationWhy;
    if (!CheckValidationRequirement(validationWhy)) {
        std::printf("FAILED: %s: %s\n", suite, validationWhy.c_str());
        std::fflush(stdout);
        std::_Exit(1);
    }
    std::printf("%s: %s\n", suite, fixture->Describe().c_str());
    std::fflush(stdout);
    return fixture;
}

} // namespace Supersonic::test
