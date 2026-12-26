#include "editor/DataAssetDocument.hpp"

#include "core/AssetDatabase.hpp"
#include "core/AtomicFile.hpp"

#include <cmath>
#include <fstream>
#include <iterator>
#include <ostream>
#include <utility>

namespace Supersonic {

namespace {

bool readRecord(const std::string& path, DataAsset& out, std::vector<std::string>& warnings, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        error = path + " cannot be opened.";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    DataParse parsed = ParseDataAsset(text, out);
    if (!parsed.ok) {
        error = path + ": " + parsed.error + ".";
        return false;
    }
    out.path = path;
    warnings = std::move(parsed.warnings);
    return true;
}

// A number a file cannot hold would be saved as something else.
bool isFinite(const DataValue& value) {
    switch (KindOf(value)) {
        case DataKind::Float: return std::isfinite(std::get<float>(value));
        case DataKind::Vec2: { const auto& v = std::get<glm::vec2>(value); return std::isfinite(v.x) && std::isfinite(v.y); }
        case DataKind::Vec3: { const auto& v = std::get<glm::vec3>(value); return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
        case DataKind::Vec4: { const auto& v = std::get<glm::vec4>(value); return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }
        default: return true;
    }
}

}  // namespace

void DataAssetDocument::take(DataAsset asset, std::vector<std::string> warnings) {
    m_working = std::move(asset);
    m_saved = m_working;
    m_warnings = std::move(warnings);
    m_undo.clear();
    m_redo.clear();
    m_gesture = kNone;
    m_changedOnDisk = false;
}

bool DataAssetDocument::Open(const std::string& path, std::string& error) {
    const std::string key = AssetDatabase::NormalisePath(path);
    if (m_open && key == m_path) return true;
    if (Dirty()) {
        error = m_path + " has unsaved edits: save or revert them before opening " + path + ".";
        return false;
    }
    DataAsset loaded;
    std::vector<std::string> warnings;
    if (!readRecord(key, loaded, warnings, error)) return false;
    take(std::move(loaded), std::move(warnings));
    m_path = key;
    m_open = true;
    return true;
}

void DataAssetDocument::Close() {
    take(DataAsset{}, {});
    m_path.clear();
    m_open = false;
}

bool DataAssetDocument::Set(std::size_t field, DataValue value) {
    if (!m_open || field >= m_working.fields.size()) return false;
    DataValue& current = m_working.fields[field].value;
    if (value.index() != current.index() || !isFinite(value) || value == current) return false;
    if (m_gesture != field) {
        m_undo.push_back(m_working.fields);
        if (m_undo.size() > kMaxUndo) m_undo.erase(m_undo.begin());
        m_gesture = field;
    }
    m_redo.clear();
    current = std::move(value);
    return true;
}

bool DataAssetDocument::Undo() {
    if (m_undo.empty()) return false;
    m_redo.push_back(std::move(m_working.fields));
    m_working.fields = std::move(m_undo.back());
    m_undo.pop_back();
    m_gesture = kNone;
    return true;
}

bool DataAssetDocument::Redo() {
    if (m_redo.empty()) return false;
    m_undo.push_back(std::move(m_working.fields));
    m_working.fields = std::move(m_redo.back());
    m_redo.pop_back();
    m_gesture = kNone;
    return true;
}

bool DataAssetDocument::Save(std::string& error) {
    if (!m_open) {
        error = "no data asset is open.";
        return false;
    }
    AtomicFile file(m_path, true);
    if (!file.IsOpen()) {
        error = m_path + " cannot be written.";
        return false;
    }
    file.Stream() << WriteDataAsset(m_working);
    if (!file.Commit()) {
        error = m_path + " cannot be written.";
        return false;
    }
    m_saved = m_working;
    m_warnings.clear();
    m_changedOnDisk = false;
    m_gesture = kNone;
    return true;
}

bool DataAssetDocument::Revert(std::string& error) {
    DataAsset loaded;
    std::vector<std::string> warnings;
    if (!m_open || !readRecord(m_path, loaded, warnings, error)) return false;
    take(std::move(loaded), std::move(warnings));
    return true;
}

void DataAssetDocument::OnFileChanged(const std::string& path) {
    if (!m_open || AssetDatabase::NormalisePath(path) != m_path) return;
    DataAsset loaded;
    std::vector<std::string> warnings;
    std::string error;
    if (!readRecord(m_path, loaded, warnings, error)) {
        // Half written or wrong: the copy stays, and the window says the disk has moved on.
        m_changedOnDisk = true;
        return;
    }
    if (loaded.type == m_saved.type && loaded.fields == m_saved.fields) return;
    if (Dirty()) {
        m_changedOnDisk = true;
        return;
    }
    take(std::move(loaded), std::move(warnings));
}

}  // namespace Supersonic
