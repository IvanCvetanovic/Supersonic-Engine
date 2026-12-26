#include "editor/ExportRunner.hpp"

#include "core/UIFonts.hpp"

#include <exception>
#include <iterator>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

constexpr const char* kConventionalFontTable = "assets/fonts/fonts.json";

// A name as the program's own file names are: the narrow string fs::path reads (the code page on Windows, the bytes elsewhere). Preset files are UTF-8.
std::string nativeName(const std::string& utf8) {
    return ExportPathFromUtf8(utf8).generic_string();
}

// `file` as named from the project root: an absolute one, or one that goes through the root however it is spelled (a link to the folder included, as a
// shell's $PWD keeps one), loses it. What is outside the root stays as it was, and the packager refuses it.
std::string fromRoot(const std::string& file, const fs::path& root) {
    std::error_code ec;
    const fs::path given = fs::absolute(fs::path(file), ec).lexically_normal();
    if (ec) return file;
    const fs::path project = root.empty() ? fs::path(".") : root;
    // Up from the file to the folder that IS the root, by identity; the names passed on the way are its name from the project. A linked folder inside
    // the project keeps its own name, since only the folders above are asked.
    fs::path below;
    for (fs::path at = given; !at.empty(); at = at.parent_path()) {
        std::error_code same;
        if (fs::equivalent(at, project, same)) return below.empty() ? file : below.generic_string();
        if (at == at.parent_path()) break;
        below = below.empty() ? at.filename() : at.filename() / below;
    }
    return file;
}

PackageReport refused(const std::string& reason) {
    PackageReport report;
    report.status = PackageReport::Status::Refused;
    report.message = "Nothing was packaged: " + reason;
    report.notes.push_back(reason);
    return report;
}

} // namespace

const char* HostExportPlatform() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

bool PackageOptionsFor(const ExportPreset& preset, const std::filesystem::path& projectRoot, const std::string& openScene, PackageOptions& out,
                       std::string& error) {
    out = PackageOptions{};
    error.clear();
    if (!preset.platform.empty() && preset.platform != HostExportPlatform() && preset.executable.empty()) {
        error = "preset \"" + preset.name + "\" is for " + preset.platform + " and names no Executable; the running program is a " +
                HostExportPlatform() + " one";
        return false;
    }
    try {
        out.strict = true;
        out.projectRoot = projectRoot;
        out.outputFolder = ExportPathFromUtf8(preset.output);
        out.executable = ExportPathFromUtf8(preset.executable);
        out.libraryFolder = ExportPathFromUtf8(preset.libraries);
        out.startupScene = !preset.startupScene.empty() ? nativeName(preset.startupScene)
                           : !openScene.empty()         ? fromRoot(openScene, projectRoot)
                                                        : std::string();
        out.title = preset.title;
        out.width = preset.width;
        out.height = preset.height;
        out.fullscreen = preset.fullscreen;
        out.inputMap = nativeName(preset.inputMap);
        out.copyLibraries = preset.copyLibraries;
        out.writeManifest = preset.writeManifest;
        out.requireTrees = preset.requireTrees;
        out.notices = preset.notices;
        out.packName = preset.pack;
        for (const std::string& tree : preset.trees) out.trees.push_back(nativeName(tree));
        out.excludes = preset.exclude;

        // The UI fonts: the preset's table, else the one that is loaded, else the project's conventional one. A table's faces are read without being
        // defined, so that an export changes nothing about the editor's own text.
        const std::string conventional = kConventionalFontTable;
        std::error_code ec;
        std::string table;
        if (!preset.fonts.empty()) {
            table = nativeName(preset.fonts);
        } else if (!UIFonts::TablePath().empty()) {
            // As the editor loaded it, which may be by its whole path (--fonts): named from the project, or the packager refuses it.
            out.fontTable = fromRoot(UIFonts::TablePath(), projectRoot);
            for (const std::string& face : UIFonts::Files()) out.fontFiles.push_back(fromRoot(face, projectRoot));
        } else if (fs::is_regular_file(projectRoot / conventional, ec)) {
            table = conventional;
        }
        if (!table.empty()) {
            out.fontTable = table;
            const UIFonts::Table read = UIFonts::ReadTable((projectRoot / table).string());
            if (!read.ok) {
                // A table that is not there is refused by the packager's own check; one that is there and cannot be read is refused here.
                if (fs::exists(projectRoot / table, ec)) {
                    error = read.message;
                    return false;
                }
            }
            for (const std::string& face : read.Files()) out.fontFiles.push_back(fromRoot(face, projectRoot));
        }
    } catch (const std::exception&) {
        error = "preset \"" + preset.name + "\" holds a name this system's code page cannot hold";
        return false;
    }
    return true;
}

ExportModel::ExportModel(std::filesystem::path projectRoot) : m_root(std::move(projectRoot)) {}

std::filesystem::path ExportModel::File() const {
    return m_root / kExportPresetsFilename;
}

void ExportModel::Reload() {
    m_state = LoadExportPresets(File(), m_presets, m_error);
}

bool ExportModel::CreateDefault(const std::string& openScene, std::string& error) {
    error.clear();
    std::error_code ec;
    if (fs::exists(fs::symlink_status(File(), ec))) {
        error = ExportPathToUtf8(File()) + " is already there; it was not changed";
        Reload();
        return false;
    }
    const fs::path project = fs::absolute(m_root, ec).lexically_normal();
    // "root/." names the folder the root is, not an empty last part.
    const fs::path folder = project.has_filename() && project.filename() != "." ? project.filename() : project.parent_path().filename();
    const std::string scene = openScene.empty() ? std::string() : ExportPathToUtf8(fs::path(fromRoot(openScene, m_root)));
    // Only a scene the preset may name: one outside assets/ is left to be the one open when it is exported.
    const bool named = IsExportRelativePath(scene) && scene.rfind("assets/", 0) == 0;
    const ExportPreset preset = DefaultExportPreset(ExportPathToUtf8(folder), named ? scene : std::string(), m_root);
    if (!SaveExportPresets(File(), {preset}, error)) return false;
    Reload();
    return m_state == ExportPresetsLoad::Loaded;
}

PackageReport ExportModel::Run(std::size_t index, const std::string& openScene) const {
    if (m_state != ExportPresetsLoad::Loaded) {
        return refused(m_error.empty() ? std::string("there is no ") + kExportPresetsFilename : m_error);
    }
    if (index >= m_presets.size()) return refused("there is no preset " + std::to_string(index));
    PackageOptions options;
    std::string error;
    if (!PackageOptionsFor(m_presets[index], m_root, openScene, options, error)) return refused(error);
    return GamePackager::Package(options);
}

} // namespace Supersonic
