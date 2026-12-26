#include "core/AssetReload.hpp"

#include "core/AssetDatabase.hpp"
#include "core/AssetWatcher.hpp"

namespace Supersonic {

namespace AssetReload {

bool IsMetaPath(const std::string& path) {
    static const std::string suffix = ".meta";
    return path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
}

Outcome Dispatch(const std::string& path, Targets& targets) {
    Outcome outcome;
    if (IsMetaPath(path)) {
        const std::string asset = path.substr(0, path.size() - 5);
        outcome.reloaded |= targets.InvalidateTexture(asset);
        outcome.reloaded |= targets.InvalidateUIImage(asset);
        return outcome;
    }

    targets.NotifyEditor(path);
    outcome.reloaded |= targets.InvalidateTexture(path);
    outcome.reloaded |= targets.InvalidateMesh("file:" + path);
    outcome.reloaded |= targets.InvalidateUIImage(path);
    outcome.reloaded |= targets.InvalidateEnvironment(path);
    outcome.reloaded |= targets.ReloadMaterial(path);
    outcome.reloaded |= targets.ReloadAnimation(path);
    outcome.reloaded |= targets.ReloadAudio(path);
    outcome.reloaded |= targets.InvalidateHull(path);
    outcome.reloaded |= targets.InvalidateHeightmap(path);
    outcome.reloaded |= targets.InvalidateMeshCollider(path);
    outcome.reloaded |= targets.ReloadAnimationGraph(path);
    outcome.reloaded |= targets.ReloadRagdoll(path);
    outcome.reloaded |= targets.ReloadData(path);
    outcome.reloaded |= targets.ReloadSurfaceTable(path);
    targets.ClearPrefabCache();
    return outcome;
}

ReloadFunction AfterTheEnginesOwnMetaWrite(AssetWatcher& watcher, ReloadFunction reload) {
    // The reload is the picture's (the panel names the picture, not the sidecar); the sidecar is `MetaPathFor` of it. Acknowledged after the reload so that
    // a reload that reads the sidecar back has read what the panel wrote, and a state recorded afterwards is that same file's.
    return [&watcher, reload = std::move(reload)](const std::string& picture) {
        if (reload) reload(picture);
        watcher.Acknowledge(AssetDatabase::MetaPathFor(picture));
    };
}

} // namespace AssetReload

OpenSceneChange DecideOpenSceneChange(const std::string& changedPath, const std::string& currentPath, bool dirty, bool playing) {
    if (currentPath.empty() || changedPath.empty()) return OpenSceneChange::Ignore;
    if (AssetDatabase::NormalisePath(changedPath) != AssetDatabase::NormalisePath(currentPath)) return OpenSceneChange::Ignore;
    if (playing) return OpenSceneChange::KeptBecausePlaying;
    if (dirty) return OpenSceneChange::KeptBecauseEdited;
    return OpenSceneChange::Reload;
}

OpenSceneAnnouncement AnnounceOpenSceneChange(OpenSceneChange change, const std::string& openPath) {
    OpenSceneAnnouncement said;
    switch (change) {
        case OpenSceneChange::Ignore:
            break;
        case OpenSceneChange::Reload:
            said.log = openPath + " changed on disk and has no unsaved edits here; opening it again.";
            said.statusLine = openPath + " changed on disk: opened again.";
            break;
        case OpenSceneChange::KeptBecauseEdited:
            said.log = openPath + " changed on disk, and this scene has unsaved edits: they are kept. Save to overwrite the file, or open it again to take it.";
            said.warn = true;
            said.statusLine = openPath + " changed on disk, and this scene has unsaved edits: they are kept. Save to overwrite the file, or open it again to take it.";
            said.statusIsError = true;
            break;
        case OpenSceneChange::KeptBecausePlaying:
            // The log only. The editor's status line is a line of text above the viewport panel: drawing it shrinks the viewport by a row, which is the ViewportInfo
            // every tick records and a scene that reads the view hashes, and this answer comes from a wall-clock event (the poll runs on the steady clock). Two live
            // runs of one scene would diverge by when somebody saved its file. A scene that is not playing has no tick to move, so the other answers keep the line.
            said.log = openPath + " changed on disk while it is playing; the playing scene is left alone. Stop, then open it again.";
            said.warn = true;
            break;
    }
    return said;
}

} // namespace Supersonic
