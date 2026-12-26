#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace Supersonic {

// Absolute path of the running binary, or empty when the platform has no cheap
// way to ask.
//
// There were two copies of this before, in SupersonicApp and GamePackager, and
// they had already diverged: the packager handled macOS and paths longer than
// MAX_PATH, the app handled neither. A third copy was about to be written for
// the packaged-game check, which is one more than enough.
//
// Everything that has to work both from a build tree and from a packaged folder
// hangs off this: the script plugin sits next to the executable, and so does
// the manifest that says this is a game rather than the editor.
std::filesystem::path ExecutablePath();

// Directory containing the running binary. Empty if the path is unknown.
std::filesystem::path ExecutableDirectory();

// Where a game's engine files were found, which is also what the log says.
enum class AssetRootSource {
    // assets/shaders beside the executable: a packaged game.
    PackagedFolder,
    // assets/shaders in the directory it was launched from: the engine's own
    // root, which is how every game ran while the games lived in its tree.
    WorkingDirectory,
    // assets/shaders under the root the build named: a game built in its own
    // repository with the engine as a subproject, launched from anywhere.
    ConfiguredRoot,
    // None of them, and mounted sources (core/AssetIO.hpp) hold assets/shaders:
    // a game that mounted its own assets. The root is where its writes go.
    MountedSources,
    // None of them. The working directory is kept and the first .spv will not
    // open - the failure a run with no engine files has always had.
    Unresolved,
};

struct AssetRootChoice {
    AssetRootSource source = AssetRootSource::Unresolved;
    std::filesystem::path root;
};

// Which directory a GAME's relative paths resolve from. First match wins:
//
//   1. the executable's directory, when it holds the engine's files - a
//      packaged folder, which is true however the game was launched;
//   2. the working directory, when it holds them - a run from the engine's
//      root, and every run made before a game could live outside it;
//   3. `configuredRoot`, when it holds them - the engine checkout a game's own
//      repository builds against, named by the build (ConfiguredAssetRoot);
//   4. `mountedRoot`, when it is not empty: no directory holds them and mounted
//      sources do (HU12), so this is only where the game's writes go;
//   5. otherwise the working directory, unchanged.
//
// ONE ANSWER FOR EVERY PATH. The engine opens its files by relative path from
// many places - eighteen .spv in two renderers, the pipeline cache, the scene
// and prefab folders, the asset database's scan - and a game passes relative
// paths of its own. Moving the working directory once keeps them all agreeing,
// which is what the packaged-game anchoring already did; resolving each call
// site against a root instead would be one new rule per call site, and the
// first one missed would read a file from the wrong tree without a word.
//
// The packaged folder outranks the configured root on purpose. A build bakes
// the root as an absolute path on the machine that built it; a packaged copy
// of that game has to ignore it and use its own folder, or it would go looking
// for its shaders in someone's source checkout. And the working directory
// outranks it because that keeps every existing run exactly as it was: a run
// from the engine's root never looks at the configured root at all.
//
// Pure: `holdsEngineAssets` is the only question asked of the filesystem, so
// the rule is tested without touching one. The program asks HoldsEngineAssets.
AssetRootChoice ChooseAssetRoot(
    const std::filesystem::path& executableDirectory,
    const std::filesystem::path& workingDirectory,
    const std::filesystem::path& configuredRoot,
    const std::function<bool(const std::filesystem::path&)>& holdsEngineAssets,
    const std::filesystem::path& mountedRoot = {});

// The root the BUILD named for rule 3: SUPERSONIC_ASSET_ROOT. CMake sets it to
// the engine's own checkout when the engine is built as part of another
// project, and leaves it empty when the engine is built for itself, so the
// engine's own build carries no path and behaves as it always did. Empty means
// there is no third rule.
std::filesystem::path ConfiguredAssetRoot();

// Makes the working directory the one every relative asset path is meant to be
// relative to, and reports where that ended up. For a GAME only.
//
// The engine had two anchors that did not agree. GameRuntime::Load finds
// game.manifest relative to the EXECUTABLE, because a game is normally launched
// from somewhere other than its own folder. Everything the manifest then names
// - the startup scene, every shader, every texture and model and material and
// audio path inside that scene - is opened relative to the WORKING DIRECTORY.
//
// The two coincide only while the working directory happens to be the game
// folder. Start the same executable from anywhere else and it finds its
// manifest, opens a window under the right title, and then dies during pipeline
// creation on a .spv it cannot open - before initECS, before the scene is even
// reached, so none of the other broken paths get far enough to be blamed.
//
// Whichever anchor wins, both have to use it; ChooseAssetRoot decides which.
// For the editor the working directory is left alone: it is launched from the
// project root on purpose, and the build tree is not laid out like a packaged
// folder.
//
// The directory moves for rules 1, 3 and 4 only. Every RELATIVE path resolves
// from the new one afterwards, including a relative --screenshot, --record or
// --replay - as it always has for a packaged game.
//
// `packedAssetsBesideExecutable` (HU12): the game's pack, mounted from the executable's folder, holds its assets/shaders, so that folder is the game's own although
// nothing of it is a loose file there. A game that mounted its assets itself (no manifest pack) is found by asking the mounts for assets/shaders: its root is then the
// executable's folder, or on Android the app's private storage (an app may not write where its program is).
AssetRootChoice AnchorAssetRoot(bool packedAssetsBesideExecutable = false);

// Whether `directory` holds the engine's runtime files. The question
// ChooseAssetRoot asks of each candidate: assets/shaders, and why that and not
// assets alone is in LooksLikeAPackagedFolder, which is the same question.
bool HoldsEngineAssets(const std::filesystem::path& directory);

// Whether `directory` is laid out the way a PACKAGED game is, rather than the
// way a build tree is. The judgement behind rule 1 above.
//
// Split out so it can be tested. Anchoring is an action with a process-wide
// effect - it moves the working directory - and a test that called it would
// change where every later test in the same binary resolves its fixtures. The
// decision is a pure question about a path, so it is asked separately, the same
// way RenderSystem::SortOpaqueDraws is reachable without a GPU.
bool LooksLikeAPackagedFolder(const std::filesystem::path& directory);

// Where relative asset paths resolve from. The working directory, named so that
// code reads as though it means it.
std::filesystem::path AssetRoot();

// Where a game writes what belongs to the PLAYER rather than to the
// installation: saves, settings, screenshots.
//
// The engine had no answer to this, and both obvious answers ship a broken
// game. Beside the executable fails the moment the game is installed where a
// user cannot write, which on Windows is the default install location and is
// not something the player did wrong. The working directory is wherever the
// shortcut happened to point, so two launches of the same game can disagree
// about where its save is.
//
// `application` names the game's own folder inside the location the PLATFORM
// nominates:
//
//   Windows   %APPDATA%\<application>
//   macOS     ~/Library/Application Support/<application>
//   Linux     $XDG_DATA_HOME/<application>, else ~/.local/share/<application>
//
// Godot spells this `user://` and a game reaches for it before almost anything
// else. It is one function because the alternative is every game inventing its
// own, which is how the three executable-path copies above came to disagree.
//
// Read from the environment rather than through SHGetKnownFolderPath, and the
// reason is the cross-toolchain build: the whole of SupersonicCore compiles
// under MinGW-w64 today with no Windows-SDK-only link dependency, and that
// property is worth more here than the marginal robustness of the shell API.
// %APPDATA% is what the shell API would return anyway.
//
// CREATES the directory. Every caller would have to, and forgetting is silent -
// a save that returns false on the first launch and on every launch after.
//
// The name is SANITISED, not trusted: it becomes a path component, and a title
// carrying a separator or a `..` would otherwise write outside the folder it
// names. Returns empty for a name with nothing usable left in it, for one that is a
// Windows device name once cleaned ("Con", "nul", "COM1": a folder that cannot be made
// there, and a save that moves between machines must not depend on which one it is on),
// and for a platform that will not say where home is - a game that cannot persist is
// still playable, and that is a better answer than writing somewhere
// unpredictable.
std::filesystem::path UserDataDirectory(const std::string& application);

// The sanitisation UserDataDirectory applies, on its own.
//
// Split out for the same reason LooksLikeAPackagedFolder is: the function
// around it touches the real filesystem and the real environment, and the
// question "what does this name become" is pure.
std::string SanitiseForPathComponent(const std::string& name);

// ---- Where a player's files go, and which names a game may give them (S20) ------------------------------------------------

// Where the player's data lives for THIS run when it is not the platform's folder: a test, a replay on a build machine, a
// second profile, a game run from a USB stick. The folder given REPLACES the platform's root (%APPDATA%, Application Support,
// $XDG_DATA_HOME), and the game's own sanitised folder name is still appended: two games run with one override do not share a
// folder, and a game does not have to know it was given one.
//
// Where it comes from, first match: SetUserDataRoot (what `--user-data <dir>` calls), then the environment variable
// SUPERSONIC_USER_DATA. An override that is not an absolute path is REFUSED, not guessed at and not ignored: UserDataDirectory
// returns empty for it, because a relative one would put a player's files wherever the game happened to be started, and falling
// back to the real folder would make a test that asked for a scratch one write to the player's own. Empty clears the setting.
// Process-global and not thread safe against a concurrent UserDataDirectory call: it is set once, at startup, by the code that
// parses the command line.
void SetUserDataRoot(const std::filesystem::path& root);

// The override in force (SetUserDataRoot's, else the environment variable's), made no more absolute than it was given: empty
// when there is none. Not the folder UserDataDirectory returns, which also carries the game's name.
std::filesystem::path UserDataRoot();

// Whether `relative` is a name a game may give a file under its user-data folder: one to eight parts separated by '/', each
// of one to 100 characters from [A-Za-z0-9 ._-], not beginning with a dot, not ending in a dot or a space, not a Windows
// device name (CON, PRN, AUX, NUL, COM0 to 9, LPT0 to 9, with or without an extension, and with or without spaces after the base), and not ending in what UserFile
// makes beside a file (".bak", ".bad-N", ".tmp-token", in any letter case: the file systems Windows uses do not tell them apart). The names a game uses are its own and the folder is the player's:
// a '..', a drive letter, a backslash or an absolute path never reaches the join. `why` says which rule a refusal broke.
bool IsSafeUserRelativePath(const std::string& relative, std::string* why = nullptr);

// <UserDataDirectory(application)>/<relative>, or empty (with `why`) when the folder is not available or the name is not
// safe. Creates the game's folder, as UserDataDirectory does, and nothing below it: UserFile::WriteAtomic makes the rest.
std::filesystem::path UserDataFile(const std::string& application, const std::string& relative, std::string* why = nullptr);

} // namespace Supersonic
