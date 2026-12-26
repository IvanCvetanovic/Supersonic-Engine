#pragma once

// THE APK'S ASSETS AS A SOURCE (HU12, ARCHITECTURE.md 8ac), over the NDK's AAssetManager.
//
// The engine mounts nothing by itself: a game mounts in its SupersonicMain, before it makes the app. When what it mounts holds assets/shaders and no folder does, the app
// (for a game, per its manifest) moves the working directory to the app's private storage (Android::InternalDataPath()), so that relative writes such as
// cache/pipeline_cache.bin and a model's extracted textures have somewhere to go. With the activity's asset manager
// (Android::App()->activity->assetManager):
//
//     std::string error;
//     AssetIO::Mount(Android::MakeApkAssetSource(manager, "", error));                 // the APK's assets/ as the game folder, or
//     AssetIO::Mount(PackSource::Open(Android::OpenApkPackReader(manager, "game.sspk", error), "game.sspk", error));   // one pack in them
//
// `prefix` is the folder inside the APK's assets that is the game folder ("" for their root). AAssetDir lists a folder's files and never its folders, so a source
// lists what is below a folder, and knows a folder that holds only folders, from supersonic.assetindex (`SupersonicPack index`, core/AssetIndex.hpp) at the
// prefix; without one, listing is the folder's own files. Keep a pack stored uncompressed in the APK (aaptOptions { noCompress "sspk" }), so that a read seeks
// in it and does not inflate all of it.
//
// NOT COMPILED WITH AN NDK where it was written: see docs/planning/2026-12-05-local-testing-queue.md, BK.HU12.

#if defined(__ANDROID__)

#include <memory>
#include <string>

#include "core/AssetIO.hpp"
#include "core/PackFile.hpp"

struct AAssetManager;

namespace Supersonic::Android {

// Null with `error` for no manager, a prefix that is not a logical path, or an index that cannot be read as one.
std::shared_ptr<const AssetIO::AssetSource> MakeApkAssetSource(AAssetManager* manager, const std::string& prefix, std::string& error);

// A pack that is one asset of the APK, opened afresh for each read (an AAsset is used from one thread at a time). Null with `error` when it cannot be opened.
std::shared_ptr<const PackReader> OpenApkPackReader(AAssetManager* manager, const std::string& asset, std::string& error);

} // namespace Supersonic::Android

#endif
