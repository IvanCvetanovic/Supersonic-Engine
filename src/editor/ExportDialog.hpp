#pragma once

// File > Export... (X5): the project's export presets, listed by name, platform and output, with Export and Close; "Create default preset" when there is no
// file; the parse error and Close only when there is one that cannot be used. Every answer is ExportModel's (editor/ExportRunner.hpp).

#include "editor/ExportRunner.hpp"

#include <cstddef>
#include <filesystem>
#include <string>

namespace Supersonic {

class ExportDialog {
public:
    explicit ExportDialog(std::filesystem::path projectRoot = ".") : m_model(std::move(projectRoot)) {}

    // Reads the file again and shows the dialog from the next frame.
    void Open();
    bool IsOpen() const { return m_open; }
    const ExportModel& Model() const { return m_model; }

    // Draws the modal while it is open. Returns a line for the status bar when an export ran or a file was written, "" otherwise; `isError` says whether
    // the line is a failure.
    std::string OnImGuiRender(const std::string& openScene, bool& isError);

private:
    ExportModel m_model;
    bool m_open{false};
    bool m_requestOpen{false};
    std::size_t m_selected{0};
};

} // namespace Supersonic
