#pragma once

// `SupersonicEngine --package <dir>` (S33): a package made from a command line, with no window and no Vulkan instance.
//
//   --package <dir>          the folder to write (required; may be absolute)
//   --preset <name>          a preset of export_presets.json in the working directory, <dir> replacing its Output
//   --package-scene <scene>  the scene the package starts in, replacing the preset's
//   --help                   the usage of the three
//
// ITS OWN GRAMMAR: a line with --package on it is wholly this command's, and any other word on it is refused by name, so that
// nothing a game's LaunchOptions accepts changes what is packaged. Each word at most once. The export is strict (every refusal of
// the dialog's export applies), stdout is ONE JSON line,
//   {"ok":true,"folder":"<absolute>","files":57,"bytes":12345,"skipped":["assets/fonts"],"notes":[]}
// with a failure's reason first in "notes" and on stderr, and the exit status says which it was: 0 packaged, 1 partial (something
// was written), 2 refused (nothing was written).

#include <filesystem>
#include <string>
#include <vector>

namespace Supersonic::ExportCommand {

struct Line {
    std::string folder;   // --package
    std::string preset;   // --preset
    std::string scene;    // --package-scene
    bool help{false};
};

struct Outcome {
    int exitCode{2};
    std::string json;     // the one line, without its newline
    std::string reason;   // empty when it packaged
};

// The arguments after the program's name, as UTF-8: on Windows from the wide command line, since argv is in the code page, which
// cannot hold every folder's name.
std::vector<std::string> Arguments(int argc, const char* const* argv);

// Whether the line is this command's.
bool Wants(const std::vector<std::string>& arguments);

// False with `error` for any word that is not one of the four, one said twice, or one with no value.
bool Parse(const std::vector<std::string>& arguments, Line& line, std::string& error);

// Packages from the project at `projectRoot`. `program` is the program to package where the preset names none; empty is the
// running one (a suite hands in a made-up one).
Outcome Run(const Line& line, const std::filesystem::path& projectRoot, const std::filesystem::path& program = {});

// A refused command line, in the form Run answers in.
Outcome Refused(const std::string& reason);

const char* Usage();

} // namespace Supersonic::ExportCommand
