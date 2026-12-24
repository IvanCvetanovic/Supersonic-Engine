#include "editor/ExportCommand.hpp"

#include "core/ExportPreset.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"
#include "editor/ExportRunner.hpp"

#include <algorithm>
#include <cstdint>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;

namespace Supersonic::ExportCommand {

namespace {

// A message as the line holds it: escaped, and what is not UTF-8 (an operating system's error text in another code page) made
// readable rather than left to break the JSON.
std::string quoted(const std::string& text) {
    std::string clean = text;
    if (!Json::IsValidUtf8(clean)) {
        std::replace_if(clean.begin(), clean.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; }, '?');
    }
    return "\"" + Json::Escape(clean) + "\"";
}

std::string quotedList(const std::vector<std::string>& items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) out += (i == 0 ? "" : ",") + quoted(items[i]);
    return out + "]";
}

Outcome answer(const PackageReport& report, const std::string& folder) {
    Outcome outcome;
    outcome.exitCode = report.status == PackageReport::Status::Packaged ? 0 : report.status == PackageReport::Status::Partial ? 1 : 2;
    if (outcome.exitCode != 0) outcome.reason = report.notes.empty() ? report.message : report.notes.front();
    outcome.json = std::string("{\"ok\":") + (outcome.exitCode == 0 ? "true" : "false") +
                   ",\"folder\":" + quoted(report.folder.empty() ? folder : report.folder) +
                   ",\"files\":" + std::to_string(report.files.size()) + ",\"bytes\":" + std::to_string(report.bytes) +
                   ",\"skipped\":" + quotedList(report.skipped) + ",\"notes\":" + quotedList(report.notes) + "}";
    return outcome;
}

Outcome refused(const std::string& reason, const std::string& folder) {
    PackageReport report;
    report.status = PackageReport::Status::Refused;
    report.message = reason;
    report.notes.push_back(reason);
    return answer(report, folder);
}

} // namespace

std::vector<std::string> Arguments(int argc, const char* const* argv) {
    std::vector<std::string> arguments;
#if defined(_WIN32)
    // The wide line, when it is this process's own (the same number of words), so that a folder's name outside the code page
    // is not turned into question marks before it is read.
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        if (count == argc) {
            for (int i = 1; i < count; ++i) {
                const std::u8string word = fs::path(wide[i]).u8string();   // as typed, '\' included
                arguments.emplace_back(word.begin(), word.end());
            }
            LocalFree(wide);
            return arguments;
        }
        LocalFree(wide);
    }
#endif
    for (int i = 1; i < argc; ++i) arguments.emplace_back(argv[i]);
    return arguments;
}

bool Wants(const std::vector<std::string>& arguments) {
    return std::find(arguments.begin(), arguments.end(), "--package") != arguments.end();
}

bool Parse(const std::vector<std::string>& arguments, Line& line, std::string& error) {
    line = Line{};
    error.clear();
    struct Option {
        const char* name;
        const char* needs;
        std::string* value;
        bool given;
    };
    Option options[] = {{"--package", "a folder", &line.folder, false},
                        {"--preset", "a name", &line.preset, false},
                        {"--package-scene", "a scene", &line.scene, false}};
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        if (argument == "--help") {
            line.help = true;
            continue;
        }
        Option* option = nullptr;
        for (Option& candidate : options) {
            if (argument == candidate.name) option = &candidate;
        }
        if (option == nullptr) {
            error = "'" + argument + "' cannot be given with --package";
            return false;
        }
        if (option->given) {
            error = argument + " is given twice";
            return false;
        }
        if (i + 1 >= arguments.size() || arguments[i + 1].empty() || arguments[i + 1].rfind("--", 0) == 0) {
            error = argument + " needs " + option->needs;
            return false;
        }
        option->given = true;
        *option->value = arguments[++i];
    }
    return true;
}

Outcome Refused(const std::string& reason) {
    return refused(reason, std::string());
}

Outcome Run(const Line& line, const std::filesystem::path& projectRoot, const std::filesystem::path& program) {
    std::error_code ec;
    fs::path out;
    try {
        out = ExportPathFromUtf8(line.folder);
    } catch (const std::exception&) {
        return refused("this system's code page cannot hold the folder's name", line.folder);
    }
    const fs::path asked = fs::absolute(out.is_absolute() ? out : projectRoot / out, ec).lexically_normal();
    const std::string folder = ExportPathToUtf8(asked);

    ExportPreset preset;
    if (line.preset.empty()) {
        const fs::path name = asked.has_filename() ? asked.filename() : asked.parent_path().filename();
        preset = DefaultExportPreset(ExportPathToUtf8(name), std::string(), projectRoot);
    } else {
        std::vector<ExportPreset> presets;
        std::string error;
        const ExportPresetsLoad state = LoadExportPresets(projectRoot / kExportPresetsFilename, presets, error);
        if (state == ExportPresetsLoad::Missing) return refused(std::string("there is no ") + kExportPresetsFilename + " here", folder);
        if (state != ExportPresetsLoad::Loaded) return refused(error, folder);
        const auto found = std::find_if(presets.begin(), presets.end(), [&](const ExportPreset& p) { return p.name == line.preset; });
        if (found == presets.end()) {
            return refused(std::string(kExportPresetsFilename) + " has no preset named \"" + line.preset + "\"", folder);
        }
        preset = *found;
    }
    // The line's scene goes in as the open one does in the editor, so that a whole path inside the project is named from it.
    std::string scene;
    if (!line.scene.empty()) {
        preset.startupScene.clear();
        try {
            scene = ExportPathFromUtf8(line.scene).generic_string();
        } catch (const std::exception&) {
            return refused("this system's code page cannot hold the scene's name", folder);
        }
    }

    PackageOptions options;
    std::string error;
    if (!PackageOptionsFor(preset, projectRoot, scene, options, error)) return refused(error, folder);
    // No scene is open here, and a guess once shipped the wrong one.
    if (options.writeManifest && options.startupScene.empty()) {
        return refused("there is no startup scene: give --package-scene, or name StartupScene in the preset", folder);
    }
    options.outputFolder = out;
    if (options.executable.empty()) options.executable = program;
    return answer(GamePackager::Package(options), folder);
}

const char* Usage() {
    return "\nPackaging without a window (SupersonicEngine only; a line with --package takes no other flag):\n"
           "  --package <dir>          package the project in the working directory into <dir>\n"
           "  --preset <name>          a preset of export_presets.json, <dir> replacing its Output\n"
           "  --package-scene <scene>  the scene the package starts in (needed when no preset names one)\n"
           "                           One JSON line on stdout; exits 0 packaged, 1 partial (something was\n"
           "                           written), 2 refused (nothing was written).\n";
}

} // namespace Supersonic::ExportCommand
