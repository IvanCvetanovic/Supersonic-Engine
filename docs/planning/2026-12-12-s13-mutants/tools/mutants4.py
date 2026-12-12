# The mutants of S13 stage 4 (named UI font faces): (id, file, old, new, what it breaks, and optionally the suites that can see it).
# Each is applied to the scratch worktree, built, and the suites are run; the harness records which fail.
# Run: MUTANTS_MODULE=mutants4 python3 run_mutants.py WT OUT [id,id,...|all]
UFC = 'src/core/UIFonts.cpp'
US = 'src/core/UISystem.cpp'
CODEC = 'src/core/ComponentCodec.cpp'
GR = 'src/core/GameRuntime.cpp'
LO = 'src/core/LaunchOptions.cpp'
PK = 'src/editor/GamePackager.cpp'

DEFAULT_SUITES = ['test_uitext']
UT = ['test_uitext']
UTP = ['test_uitext', 'test_packaging']
SER = ['test_serialize', 'test_undo']
GRT = ['test_gameruntime']
LOT = ['test_launchoptions']
PKT = ['test_packaging']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- UIFonts::Define and the queue
m('s4-define-empty-name', UFC, 'if (name.empty() || files.empty()) return false;', 'if (files.empty()) return false;', 'a face with no name is defined', UT)
m('s4-define-no-files', UFC, 'if (name.empty() || files.empty()) return false;', 'if (name.empty()) return false;', 'a face with no file is defined', UT)
m('s4-define-empty-file-name', UFC, '        if (file.empty()) return false;\n', '        (void)file;\n', 'a face with an empty file name in its list is defined', UT)
m('s4-define-order-lost', UFC, 'if (found == all.end()) order().push_back(name);', 'if (found != all.end()) order().push_back(name);', 'a new face is not put in the definition order (Files() and the build lose it)', UTP)
m('s4-define-order-duplicated', UFC, 'if (found == all.end()) order().push_back(name);', '(void)found;\n    order().push_back(name);', 'a face defined again is listed twice in the definition order', UTP)
m('s4-define-keeps-built-font', UFC, '    face.files = files;\n    face.font = nullptr;\n    face.queued = true;', '    face.files = files;\n    face.queued = true;', 'a face defined again keeps the font it was built with', UT)
m('s4-define-not-requeued', UFC, '    face.font = nullptr;\n    face.queued = true;\n    ++g_generation;\n    return true;', '    face.font = nullptr;\n    ++g_generation;\n    return true;', 'a face defined again is not built again', UT)
m('s4-define-files-not-replaced', UFC, '    face.files = files;\n    face.font = nullptr;', '    face.font = nullptr;', 'a face defined again keeps its old files', UTP)
m('s4-define-generation-not-bumped', UFC, '    face.queued = true;\n    ++g_generation;\n    return true;', '    face.queued = true;\n    return true;', 'defining a face does not move Generation()', UT)

# ---- UIFonts::LoadTable
m('s4-table-cwd-relative', UFC, 'files.push_back(given.is_absolute() ? given.generic_string() : (folder / given).generic_string());', 'files.push_back(given.generic_string());', 'a face file is relative to the working directory and not to the table', UT)
m('s4-table-path-not-kept', UFC, '    tablePath() = path;\n    const fs::path folder', '    const fs::path folder', 'TablePath() does not say where the table was read from (the packager cannot copy it)', UTP)
m('s4-table-root-not-object', UFC, 'if (!Json::Parse(text, root, error) || !root.IsObject()) {', 'if (!Json::Parse(text, root, error)) {', 'a table that is JSON and not an object is not refused here', UT)
m('s4-table-no-fonts-key', UFC, 'if (!root.Has("Fonts") || !root["Fonts"].IsObject()) {', 'if (!root["Fonts"].IsObject()) {', 'the Has() half of the Fonts check is gone', UT)
m('s4-table-fonts-not-object', UFC, 'if (!root.Has("Fonts") || !root["Fonts"].IsObject()) {', 'if (!root.Has("Fonts")) {', 'a Fonts value that is not an object is accepted', UT)
m('s4-table-empty-list-ok', UFC, 'bool good = list.IsArray() && !list.AsArray().empty();', 'bool good = list.IsArray();', 'a face with an empty file list is accepted', UT)
m('s4-table-non-string-file-ok', UFC, 'if (!item.IsString() || item.AsString("").empty()) {', 'if (item.AsString("").empty()) {', 'a file name that is a number is accepted (read as an empty name, refused: the check is doubled)', UT)
m('s4-table-empty-file-ok', UFC, 'if (!item.IsString() || item.AsString("").empty()) {', 'if (!item.IsString()) {', 'an empty file name is accepted in a table', UT)
m('s4-table-bad-face-not-refused', UFC, '        if (!good) {\n            result.message', '        if (false) {\n            result.message', 'a face that is not a list of file names is passed over without a word', UT)
m('s4-table-bad-face-not-stopped', UFC, "is not a non-empty list of file names\";\n            return result;", "is not a non-empty list of file names\";", 'a bad face sets the message and the table goes on and says ok', UT)
m('s4-table-count-none', UFC, '        ++result.faces;\n', '', 'no face is counted', UT)
m('s4-table-not-defined', UFC, '        Define(name, files);   // cannot be refused: the name and every file name were checked above\n', '', 'a face of a good table is counted and not defined', UT)
m('s4-table-open-reason', UFC, 'result.message = "the font table \'" + path + "\' cannot be opened";', 'result.message = "";', 'a table that cannot be opened is refused without a reason', UT)
m('s4-table-parse-reason', UFC, '(error.empty() ? "" : ": " + error)', '""', 'the parser\'s own reason is dropped from the message', UT)

# ---- UIFonts::FlushPending and the context
m('s4-flush-no-default-first', UFC, '        if (io.Fonts->Fonts.Size == 0) io.Fonts->AddFontDefault();', '', 'the first face of the table becomes the default font of every label that names none', UT)
m('s4-flush-default-added-again', UFC, '        if (io.Fonts->Fonts.Size == 0) io.Fonts->AddFontDefault();', '        io.Fonts->AddFontDefault();', 'the default font is added again before every face', UT)
m('s4-flush-merge-always', UFC, 'config.MergeMode = primary != nullptr;', 'config.MergeMode = true;', 'the first file of a face is merged into the font before it (the default)', UT)
m('s4-flush-merge-never', UFC, 'config.MergeMode = primary != nullptr;', 'config.MergeMode = false;', 'the later files of a face are separate fonts and not a fallback', UT)
m('s4-flush-owned-by-atlas-false', UFC, 'config.FontDataOwnedByAtlas = true;', 'config.FontDataOwnedByAtlas = false;', 'the atlas does not free the font bytes (a leak: only LeakSanitizer sees it)', UT)
m('s4-flush-no-magic-check', UFC, 'if (!looksLikeAFont(bytes)) {', 'if (!looksLikeAFont(bytes) && false) {', 'a file that is not a font reaches ImGui\'s loader', UT)
m('s4-magic-otto', UFC, 'tag == 0x4F54544Fu /* OTTO */ || ', '', 'an OpenType file with CFF outlines is not a font', UT)
m('s4-magic-true', UFC, 'tag == 0x74727565u /* true */ || ', '', 'an old Mac TrueType file is not a font', UT)
m('s4-magic-ttcf', UFC, ' || tag == 0x74746366u /* ttcf */;', ';', 'a collection is not a font', UT)
m('s4-magic-truetype', UFC, 'return tag == 0x00010000u || ', 'return ', 'a TrueType file is not a font', UT)
m('s4-magic-length', UFC, 'if (bytes.size() < 12) return false;', 'if (bytes.size() < 4) return false;', 'a file of 4 to 11 bytes is read as having a font header', UT)
m('s4-flush-said-every-time-unreadable', UFC, 'if (reported().insert(path).second) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': the font file', 'if (true) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': the font file', 'a file that cannot be read is said again at every build', UT)
m('s4-flush-said-every-time-not-font', UFC, 'if (reported().insert(path).second) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': \'" << path << "\' is not a font file"', 'if (true) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': \'" << path << "\' is not a font file"', 'a file that is not a font is said again at every build', UT)
m('s4-flush-said-every-time-imgui', UFC, 'if (reported().insert(path).second) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': \'" << path << "\' is not a font ImGui can read."', 'if (true) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': \'" << path << "\' is not a font ImGui can read."', 'a file ImGui refuses is said again at every build', UT)
m('s4-flush-nothing-said-unreadable', UFC, 'if (reported().insert(path).second) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': the font file', 'if (false) {\n                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face \'" << name << "\': the font file', 'a file that cannot be read is never said', UT)
m('s4-flush-no-primary', UFC, '            if (primary == nullptr) primary = added;', '', 'no file becomes the face (every face resolves to nothing)', UT)
m('s4-flush-context-not-recorded', UFC, '    if (builtInto() != context) {\n        builtInto() = context;', '    if (builtInto() != context) {', 'the context the faces were built into is not remembered', UT)
m('s4-flush-no-context-guard', UFC, '    if (context == nullptr) return;\n    auto& all = faces();', '    auto& all = faces();', 'a flush with no ImGui context is not a no-op', UT)
m('s4-flush-generation-always', UFC, '    if (any) ++g_generation;', '    (void)any;\n    ++g_generation;', 'a flush that built nothing moves Generation()', UT)
m('s4-flush-generation-never', UFC, '    if (any) ++g_generation;', '    (void)any;', 'a flush that built faces does not move Generation()', UT)
m('s4-hook-not-registered', UFC, '        ImGui::AddContextHook(context, &hook);\n', '', 'a context that goes away is not heard: its faces are believed built into the next one at its address', UT)
m('s4-flush-new-context-not-requeued', UFC, '            if (face.font != nullptr || !face.queued) {\n                face.font = nullptr;\n                face.queued = true;', '            if (face.font != nullptr || !face.queued) {\n                face.font = nullptr;', 'a second live context starts with the faces marked built', UT)
m('s4-hook-keeps-record', UFC, '    if (builtInto() == context) builtInto() = nullptr;', '', 'a context that goes away leaves the build record pointing at its address', UT)
m('s4-hook-any-context', UFC, '    if (builtInto() == context) builtInto() = nullptr;', '    builtInto() = nullptr;', 'the end of ANY hooked context forgets the build record, the live one\'s too', UT)
m('s4-table-name-empty-accepted', UFC, '        if (name.empty()) {\n            result.message = "the font table \'" + path + "\' has a face with no name";\n            return result;\n        }\n', '', 'a face with no name in a table is skipped and the table says ok', UT)
m('s4-hook-hooked-not-cleared', UFC, '    if (hookedContext() == context) hookedContext() = nullptr;\n', '', 'a context that was hooked and went away is believed still hooked', UT)

# ---- Resolve, Has, Names, Files, MissingFiles, Reset
m('s4-resolve-ignores-context', UFC, '    if (builtInto() != ImGui::GetCurrentContext()) return nullptr;   // built into another context (or none)\n', '', 'a face built into another context is handed out', UT)
m('s4-has-never', UFC, 'return faces().find(name) != faces().end();', '(void)name;\n    return false;', 'Has() says no to every name', UT)
m('s4-files-not-deduped', UFC, 'if (seen.insert(file).second) files.push_back(file);', 'files.push_back(file);', 'a file two faces share is listed twice', UTP)
m('s4-files-alphabetical', UFC, '    for (const std::string& name : order()) {\n        const auto found = faces().find(name);', '    std::vector<std::string> sorted = order();\n    std::sort(sorted.begin(), sorted.end());\n    for (const std::string& name : sorted) {\n        const auto found = faces().find(name);', 'Files() lists in alphabetical order of the faces and not as they were defined', UT)
m('s4-missing-directory-ok', UFC, 'if (!fs::is_regular_file(file, ec)) missing.push_back(file);', 'if (!fs::exists(file, ec)) missing.push_back(file);', 'a directory named as a font file counts as there', UT)
m('s4-missing-never', UFC, 'if (!fs::is_regular_file(file, ec)) missing.push_back(file);', 'if (false) missing.push_back(file);', 'MissingFiles() finds nothing missing', UT)
m('s4-reset-keeps-faces', UFC, '    faces().clear();\n    order().clear();', '    order().clear();', 'Reset forgets the order and keeps the faces', UT)
m('s4-reset-keeps-order', UFC, '    faces().clear();\n    order().clear();', '    faces().clear();', 'Reset keeps the order and forgets the faces', UT)
m('s4-reset-keeps-table-path', UFC, '    tablePath().clear();\n', '', 'Reset keeps the table path', UTP)
m('s4-reset-keeps-reported', UFC, '    reported().clear();\n', '', 'Reset keeps the list of files already said unreadable', UT)

# ---- UISystem: which face each piece of text is measured and drawn in
m('s4-face-ignores-name', US, '    ImFont* named = UIFonts::Resolve(name);\n    return named != nullptr ? named : fallback;', '    (void)name;\n    return fallback;', 'no component\'s face is looked up', UT)
m('s4-face-unknown-is-null', US, 'return named != nullptr ? named : fallback;', '(void)fallback;\n    return named;', 'a name that is not a built face gives a null font', UT)
m('s4-stack-measure-default', US, 'faceOr(text->font, font)->CalcTextSizeA(text->fontSize * scale', 'font->CalcTextSizeA(text->fontSize * scale', 'a stack row measures a label in the default font', UT)
m('s4-button-face-default', US, 'ImFont* face = faceOr(button.font, font);', 'ImFont* face = font;', 'a button\'s caption is measured and drawn in the default font', UT)
m('s4-button-draw-default', US, 'draw->AddText(face, size, origin, toColor(textColor), button.label.c_str());', 'draw->AddText(font, size, origin, toColor(textColor), button.label.c_str());', 'a button\'s caption is measured in its face and drawn in the default font', UT)
m('s4-field-face-default', US, 'ImFont* face = faceOr(field.font, font);', 'ImFont* face = font;', 'a field is measured and drawn in the default font', UT)
m('s4-field-draw-default', US, '            draw->AddText(face, size, origin,\n                          toColor(empty ? field.placeholderColor : field.textColor),', '            draw->AddText(font, size, origin,\n                          toColor(empty ? field.placeholderColor : field.textColor),', 'a field\'s text is measured in its face and drawn in the default font', UT)
m('s4-field-caret-default', US, 'face->CalcTextSizeA(size, FLT_MAX, 0.0f, before.c_str()).x;', 'font->CalcTextSizeA(size, FLT_MAX, 0.0f, before.c_str()).x;', 'the caret is placed by the default font\'s widths', UT)
m('s4-text-face-default', US, 'ImFont* face = faceOr(text.font, font);', 'ImFont* face = font;', 'a label is measured and drawn in the default font', UT)
m('s4-text-draw-default', US, 'draw->AddText(face, size, toVec(rect.min), toColor(text.color), text.text.c_str(),', 'draw->AddText(font, size, toVec(rect.min), toColor(text.color), text.text.c_str(),', 'a label is measured in its face and drawn in the default font', UT)
m('s4-text-shadow-default', US, 'draw->AddText(face, size, ImVec2(rect.min.x + drop, rect.min.y + drop),', 'draw->AddText(font, size, ImVec2(rect.min.x + drop, rect.min.y + drop),', 'a label\'s shadow is drawn in the default font', UT)

# ---- the codec's Font keys
m('s4-codec-text-font-not-written', CODEC, 'if (!text->font.empty()) out << indent << "  \\"Font\\": \\"" << Json::Escape(text->font) << "\\",\\n";', 'if (false) out << indent << "  \\"Font\\": \\"" << Json::Escape(text->font) << "\\",\\n";', 'a label\'s face is not saved', SER)
m('s4-codec-text-font-always-written', CODEC, 'if (!text->font.empty()) out << indent << "  \\"Font\\": \\"" << Json::Escape(text->font) << "\\",\\n";', 'if (true) out << indent << "  \\"Font\\": \\"" << Json::Escape(text->font) << "\\",\\n";', 'a label that names no face is saved with an empty Font key (every old scene would change on save)', SER)
m('s4-codec-text-font-unescaped', CODEC, 'Json::Escape(text->font)', 'text->font', 'a label\'s face name is written without escaping', SER)
m('s4-codec-button-font-not-written', CODEC, 'if (!button->font.empty()) out << indent << "  \\"Font\\": \\"" << Json::Escape(button->font) << "\\",\\n";', 'if (false) out << indent << "  \\"Font\\": \\"" << Json::Escape(button->font) << "\\",\\n";', 'a button\'s face is not saved', SER)
m('s4-codec-button-font-always-written', CODEC, 'if (!button->font.empty()) out', 'if (true) out', 'a button that names no face is saved with an empty Font key', SER)
m('s4-codec-button-font-unescaped', CODEC, 'Json::Escape(button->font)', 'button->font', 'a button\'s face name is written without escaping', SER)
m('s4-codec-field-font-not-written', CODEC, 'if (!field->font.empty()) out << indent << "  \\"Font\\": \\"" << Json::Escape(field->font) << "\\",\\n";', 'if (false) out << indent << "  \\"Font\\": \\"" << Json::Escape(field->font) << "\\",\\n";', 'a field\'s face is not saved', SER)
m('s4-codec-field-font-always-written', CODEC, 'if (!field->font.empty()) out', 'if (true) out', 'a field that names no face is saved with an empty Font key', SER)
m('s4-codec-field-font-unescaped', CODEC, 'Json::Escape(field->font)', 'field->font', 'a field\'s face name is written without escaping', SER)
m('s4-codec-text-font-not-read', CODEC, '        text.font = t["Font"].AsString("");\n', '', 'a label\'s face is not read', SER)
m('s4-codec-button-font-not-read', CODEC, '        button.font = b["Font"].AsString("");\n', '', 'a button\'s face is not read', SER)
m('s4-codec-field-font-not-read', CODEC, '        field.font = f["Font"].AsString("");\n', '', 'a field\'s face is not read', SER)
m('s4-codec-text-font-default-name', CODEC, 'text.font = t["Font"].AsString("");', 'text.font = t["Font"].AsString("body");', 'a label with no Font key reads as naming a face', SER)

# ---- GameRuntime: the manifest key and which table a run uses
m('s4-manifest-key-ignored', GR, 'manifest.fontTable = root["Fonts"].AsString("");', 'manifest.fontTable = "";', 'the manifest\'s Fonts key is not read', GRT)
m('s4-manifest-key-always-written', GR, '    if (!manifest.fontTable.empty()) {\n        out << ",\\n  \\"Fonts\\"', '    if (true) {\n        out << ",\\n  \\"Fonts\\"', 'a manifest with no font table is written with an empty Fonts key', GRT)
m('s4-manifest-key-never-written', GR, '    if (!manifest.fontTable.empty()) {\n        out << ",\\n  \\"Fonts\\"', '    if (false) {\n        out << ",\\n  \\"Fonts\\"', 'a font table is not written to the manifest', GRT)
m('s4-manifest-key-unescaped', GR, 'Json::Escape(manifest.fontTable)', 'manifest.fontTable', 'the table\'s path is written to the manifest without escaping', GRT)
m('s4-pick-option-ignored', GR, '    if (!optionPath.empty()) return optionPath;\n', '    (void)optionPath;\n', '--fonts does not beat the manifest', GRT)
m('s4-pick-manifest-beats-option', GR, '    if (!optionPath.empty()) return optionPath;', '    if (!optionPath.empty() && manifest.fontTable.empty()) return optionPath;', 'the manifest\'s table beats --fonts', GRT)
m('s4-pick-no-game-folder', GR, '        if (!gameFolder.empty()) {\n            const std::string beside', '        if (false) {\n            const std::string beside', 'the manifest\'s table is never looked for in the game\'s folder', GRT)
m('s4-pick-folder-unchecked', GR, 'if (exists && exists(beside)) return beside;', 'return beside;', 'the game folder\'s copy is taken whether it is there or not', GRT)
m('s4-pick-folder-needs-no-exists-fn', GR, 'if (exists && exists(beside)) return beside;', 'if (exists(beside)) return beside;', 'a null existence check is called', GRT)
m('s4-pick-manifest-fallback-lost', GR, '        return manifest.fontTable;\n    }', '        return std::string();\n    }', 'a manifest table that is not in the game folder is not used as written', GRT)
m('s4-pick-convention-ignored', GR, '    if (exists && exists(convention)) return convention;\n', '', 'assets/fonts/fonts.json is not found by convention', GRT)
m('s4-pick-convention-always', GR, 'if (exists && exists(convention)) return convention;', 'return convention;', 'the conventional path is returned whether it is there or not', GRT)
m('s4-pick-convention-path', GR, 'const std::string convention = "assets/fonts/fonts.json";', 'const std::string convention = "assets/fonts.json";', 'the conventional path is another', GRT)

# ---- LaunchOptions: --fonts
m('s4-flag-no-value-guard', LO, '            if (!value(options.fontTable)) return fail("--fonts needs a path");\n', '            value(options.fontTable);\n', '--fonts at the end of the line is not refused', LOT)
m('s4-flag-empty-value-guard', LO, '            if (options.fontTable.empty()) return fail("--fonts needs a path");\n', '', '--fonts with an empty path is not refused', LOT)
m('s4-flag-wrong-target', LO, '            if (!value(options.fontTable)) return fail("--fonts needs a path");', '            if (!value(options.screenshotUiPath)) return fail("--fonts needs a path");', '--fonts is stored as the UI screenshot\'s path', LOT)
m('s4-flag-not-in-usage', LO, '           "  --fonts <path>  load this table of UI font faces ({\\"Fonts\\": {name: [files]}}, files\\n"\n           "                  relative to the table) for this run, over the game manifest\'s Fonts key and\\n"\n           "                  assets/fonts/fonts.json (a headless run has nothing to draw and ignores it)\\n"\n', '', '--fonts is not in the usage text', LOT)

# ---- GamePackager: the fonts a game carries
m('s4-pack-fonts-dir', PK, '"prefabs", "branding", "fonts" }', '"prefabs", "branding" }', 'assets/fonts is not packaged', PKT)
m('s4-pack-outside-assets-ok', PK, 'if (relative.is_absolute() || text.rfind("assets/", 0) != 0) {', 'if (relative.is_absolute()) {', 'a table or face under another folder is "packaged" to the same relative place', PKT)
m('s4-pack-missing-ok', PK, '        note += " (the font file \'" + named + "\' is not there, so it was not packaged)";\n        return false;', '        note += " (the font file \'" + named + "\' is not there, so it was not packaged)";\n        return true;', 'a face file that is not there is packaged as if it were', PKT)
m('s4-pack-no-overwrite', PK, 'fs::copy_options::overwrite_existing, ec);\n    if (ec) {\n        note += " (failed copying " + named', 'fs::copy_options::none, ec);\n    if (ec) {\n        note += " (failed copying " + named', 'a table or face already copied by assets/fonts fails the package', PKT)
m('s4-pack-no-parent-dirs', PK, '    fs::create_directories((out / relative).parent_path(), ec);\n    fs::copy_file', '    fs::copy_file', 'a face under a folder the tree copy did not make cannot be placed', PKT)
m('s4-pack-face-failure-ignored', PK, 'for (const std::string& face : UIFonts::Files()) ok &= copyAssetFile(face, out, note);', 'for (const std::string& face : UIFonts::Files()) copyAssetFile(face, out, note);', 'a face that could not be packaged does not fail the package', PKT)
m('s4-pack-table-failure-ignored', PK, '        } else {\n            ok = false;\n        }\n    }\n\n    {\n        std::ofstream file(out / GameRuntime::kManifestFilename);', '        } else {\n        }\n    }\n\n    {\n        std::ofstream file(out / GameRuntime::kManifestFilename);', 'a table that could not be packaged does not fail the package', PKT)
m('s4-pack-key-always', PK, 'if (normalised != "assets/fonts/fonts.json") manifest.fontTable = normalised;', 'manifest.fontTable = normalised;', 'a table at the conventional path is named in the manifest', PKT)
m('s4-pack-key-never', PK, 'if (normalised != "assets/fonts/fonts.json") manifest.fontTable = normalised;', '(void)normalised;', 'a table elsewhere under assets/ is not named in the manifest (the game would not find it)', PKT)
m('s4-pack-no-faces', PK, 'for (const std::string& face : UIFonts::Files()) ok &= copyAssetFile(face, out, note);', '', 'the faces a table names are not copied', PKT)

# ---- added after the statement-deletion sweep of UIFonts.cpp (its survivors that were not equivalent)
m('s4-hook-added-every-flush', UFC, '        ImGui::AddContextHook(context, &hook);\n        hookedContext() = context;\n', '        ImGui::AddContextHook(context, &hook);\n', 'the shutdown hook is added again at every flush (one more hook on the context every frame of a game)', UT)
m('s4-flush-junk-reaches-imgui', UFC, '''                                                    << (primary != nullptr ? "; the face is built without it." : ".") << std::endl;
                }
                continue;
            }
            // Handed to the atlas''', '''                                                    << (primary != nullptr ? "; the face is built without it." : ".") << std::endl;
                }
            }
            // Handed to the atlas''', 'a file that is not a font is said so and then handed to ImGui all the same (stb_truetype reads its bytes as a table directory)', UT)
m('s4-reset-keeps-generation', UFC, '    builtInto() = nullptr;   // (the hook on a live context stays: it is cleared when that context goes)\n    ++g_generation;\n', '    builtInto() = nullptr;   // (the hook on a live context stays: it is cleared when that context goes)\n', 'Reset does not move Generation() (a memo of text measured in a face that is gone is kept)', UT)
