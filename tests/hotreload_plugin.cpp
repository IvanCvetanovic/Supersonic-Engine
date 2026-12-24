// Script plugins for test_hotreload that are REAL shared libraries, built beside the suite from
// this one file. Which of them a copy is, is a compile definition (tests/CMakeLists.txt):
//
//   KIND_GOOD       exports its version and minor with the header's own macro, registers one
//                   script, and the script reads what crosses the boundary (a 64-bit entity,
//                   a block's slot at the far end of a struct) so a layout the two sides
//                   disagree about shows as a wrong number rather than as a pass.
//   KIND_OLD        a plugin built against ABI 13: exports version 13 and no minor, as every
//                   plugin of the last revision does. The case the major bump exists for.
//   KIND_NO_MINOR   built against 14 and written by hand, with the version export and no minor.
//   KIND_NEWER      built against a header with a minor this engine does not have (14.99).
//   KIND_SWAP_A     the two halves of a swap (S30). Both register HotReloadSwapScript: A counts 1 into the script's state each pass, puts the count in position.x
//   KIND_SWAP_B     and 1 in position.y; B counts 100 and puts 2 in y. So a pass says which build ran and whether the state crossed the swap. Only A registers
//                   HotReloadGoneScript.
//
// They include nothing but the ABI header, as a plugin does: the engine's include tree is not
// what a plugin may depend on.

#include "core/ScriptPluginApi.h"

#define KIND_GOOD 0
#define KIND_OLD 1
#define KIND_NO_MINOR 2
#define KIND_NEWER 3
#define KIND_SWAP_A 4
#define KIND_SWAP_B 5

#ifndef SUPERSONIC_TEST_PLUGIN_KIND
#error "SUPERSONIC_TEST_PLUGIN_KIND says which plugin this is"
#endif

namespace {

int g_hostMinor = -1;

// Writes what it was handed into the transform, where the test reads it back. Nothing here is
// the engine's own logic: every number is a statement about the layout the plugin was built
// against agreeing with the layout the engine fills.
void probeScript(SupersonicScriptContext* ctx) {
    // The low 24 bits of the token, and its generation field.
    ctx->position[0] = static_cast<float>(ctx->entityId & 0xFFFFFFu);
    ctx->position[1] = static_cast<float>(ctx->entityId >> 53);
    // The host's minor as register saw it, plus a half so zero is not the default.
    ctx->position[2] = static_cast<float>(g_hostMinor) + 0.5f;
    // The slot nearest the end of the world block, and the last block of the context.
    ctx->rotation[0] = ctx->world->entityValid(ctx->world->opaque, ctx->entityId) ? 1.0f : 0.0f;
    ctx->log->message(ctx->log->opaque, SUPERSONIC_SCRIPT_LOG_INFO, "hotreload probe ran");
}

#if SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_A || SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_B

#if SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_A
constexpr float kSwapStep = 1.0f;
constexpr float kSwapMark = 1.0f;
#else
constexpr float kSwapStep = 100.0f;
constexpr float kSwapMark = 2.0f;
#endif

void swapScript(SupersonicScriptContext* ctx) {
    const float n = ctx->data->getState(ctx->data->opaque, ctx->entityId, "n", 0.0f) + kSwapStep;
    ctx->data->setState(ctx->data->opaque, ctx->entityId, "n", n);
    ctx->position[0] = n;
    ctx->position[1] = kSwapMark;
}

#endif

} // namespace

#if SUPERSONIC_TEST_PLUGIN_KIND == KIND_GOOD || SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_A || SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_B

SUPERSONIC_SCRIPT_PLUGIN_EXPORTS

#elif SUPERSONIC_TEST_PLUGIN_KIND == KIND_OLD

extern "C" SUPERSONIC_SCRIPT_EXPORT int SupersonicScriptPluginVersion(void) { return 13; }

#elif SUPERSONIC_TEST_PLUGIN_KIND == KIND_NO_MINOR

extern "C" SUPERSONIC_SCRIPT_EXPORT int SupersonicScriptPluginVersion(void) {
    return SUPERSONIC_SCRIPT_API_VERSION;
}

#elif SUPERSONIC_TEST_PLUGIN_KIND == KIND_NEWER

extern "C" SUPERSONIC_SCRIPT_EXPORT int SupersonicScriptPluginVersion(void) {
    return SUPERSONIC_SCRIPT_API_VERSION;
}
extern "C" SUPERSONIC_SCRIPT_EXPORT int SupersonicScriptPluginMinor(void) { return 99; }

#endif

extern "C" SUPERSONIC_SCRIPT_EXPORT void SupersonicScriptPluginRegister(SupersonicScriptHost* host) {
    if (!host || !host->registerScript) return;
    g_hostMinor = host->apiMinor;
    host->registerScript(host->opaque, "HotReloadProbeScript", &probeScript);
#if SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_A || SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_B
    host->registerScript(host->opaque, "HotReloadSwapScript", &swapScript);
#endif
#if SUPERSONIC_TEST_PLUGIN_KIND == KIND_SWAP_A
    host->registerScript(host->opaque, "HotReloadGoneScript", &probeScript);
#endif
}
