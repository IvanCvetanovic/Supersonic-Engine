#pragma once

// Running an export preset (X5): what a preset asks of the packager, and the state behind the editor's Export dialog. No ImGui here, so that the dialog's
// every answer is held by a suite (tests/test_exportpreset.cpp).

#include "core/ExportPreset.hpp"
#include "editor/GamePackager.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace Supersonic {

// "windows", "macos" or "linux": the platform this program was built for, which is the only one it can package without a program of its own.
const char* HostExportPlatform();

// What `preset` asks of the packager for a project at `projectRoot` while `openScene` is open (empty: none). Strict, always. False with `error` when the
// preset cannot be run here at all: it is for another platform and names no Executable, or a name in it cannot be written in this system's code page.
// The UI fonts are the preset's Fonts, else the table that is loaded (core/UIFonts.hpp), else assets/fonts/fonts.json when the project has one.
bool PackageOptionsFor(const ExportPreset& preset, const std::filesystem::path& projectRoot, const std::string& openScene, PackageOptions& out,
                       std::string& error);

class ExportModel {
public:
    explicit ExportModel(std::filesystem::path projectRoot = ".");

    // Reads export_presets.json again. Missing and Broken are different answers: only the first is offered a new file.
    void Reload();
    ExportPresetsLoad State() const { return m_state; }
    const std::string& Error() const { return m_error; }
    const std::vector<ExportPreset>& Presets() const { return m_presets; }
    std::filesystem::path File() const;

    // Writes a file holding DefaultExportPreset for this project and `openScene`, then reads it back. False with `error`, and nothing written, when a file
    // is already there, whatever it holds: a person's presets are never written over.
    bool CreateDefault(const std::string& openScene, std::string& error);

    // Exports preset `index` of the last Reload. A file that did not load, or an index that is not there, is a refusal.
    PackageReport Run(std::size_t index, const std::string& openScene) const;

private:
    std::filesystem::path m_root;
    ExportPresetsLoad m_state{ExportPresetsLoad::Missing};
    std::string m_error;
    std::vector<ExportPreset> m_presets;
};

} // namespace Supersonic
