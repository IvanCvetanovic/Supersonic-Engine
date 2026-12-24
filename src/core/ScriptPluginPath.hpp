#pragma once

#include <filesystem>

namespace Supersonic {

// Where the script plugin (GameScripts) is, for the app's constructor and for the headless host of HU17 to hand to the one that loads it.
//
// It lives next to the executable, so this works both from a build tree and from a packaged folder. The order of the search is the whole of
// the function, and it was SupersonicApp.cpp's own, in an anonymous namespace where nothing but the constructor could call it and no suite
// could ask it a question (HU17, C5: moved out WORD FOR WORD, so that a second caller finds the plugin the way the app does and not by a
// second, subtly different copy of the search):
//   1. beside the running executable (`GameScripts.so`, `.dll` or `.dylib`: the platform's name);
//   2. `build/Release/` and then `build/Debug/` under the WORKING directory (Release first: a Release build once loaded a stale Debug plugin);
//   3. the bare name, which the loader reports as not found: a run with no plugin has the built-in scripts only, and that is not an error.
// The answer is a path, not a promise: the first two legs return a path that exists, the last returns the name whether or not anything is there.
std::filesystem::path ScriptPluginPath();

} // namespace Supersonic
