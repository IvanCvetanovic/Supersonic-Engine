#include "editor/ContentBrowserPanel.hpp"

#include "core/AssetDatabase.hpp"
#include "core/AtomicFile.hpp"
#include "core/DataAsset.hpp"
#include "editor/EditorIcons.hpp"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include "editor/Theme.hpp"
#include "editor/ThumbnailCache.hpp"
#include "core/MaterialLibrary.hpp"
#include "imgui.h"

#include <string_view>
#include <system_error>
#include <vector>

namespace Supersonic {

// Drag payload type for a file, by extension, or nullptr for a file nothing
// accepts. Deriving both this and the icon from the extension keeps a tile that
// LOOKS draggable and a tile that IS draggable the same set.
//
// The payload carries the path as bytes including its terminator, because ImGui
// copies the payload and hands it back later - a pointer into a std::string
// that has since been rebuilt would be a dangling read at drop time.
const char* DragPayloadFor(const std::filesystem::path& path) {
    // Lower-cased, as iconForFile below already does: a tile named Rock.PNG
    // showed the image icon and could not be dragged. And every audio format
    // AudioClip decodes - the tile showed the music icon for .ogg and .mp3
    // and the drag did nothing.
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".gltf" || ext == ".glb" || ext == ".obj") return "SUPERSONIC_MESH";
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
        ext == ".tga" || ext == ".bmp")                   return "SUPERSONIC_TEXTURE";
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac") return "SUPERSONIC_AUDIO";
    if (ext == ".material")                               return "SUPERSONIC_MATERIAL";
    if (ext == ".prefab")                                 return "SUPERSONIC_PREFAB";
    if (ext == ".spv")                                    return "SUPERSONIC_SHADER";
    if (ext == ".scene")                                  return "SUPERSONIC_SCENE";
    // A raw little-endian 16-bit heightmap (S25). A grayscale PNG heightmap is a texture to the browser and carries SUPERSONIC_TEXTURE; the heightfield
    // collider's Source row accepts both.
    if (ext == ".r16" || ext == ".raw")                   return "SUPERSONIC_HEIGHTMAP";
    // HP14: a surface table's footstep and impact cues, and the table itself, are dropped on the Surface table's boxes in the inspector.
    if (ext == ".cue")                                    return "SUPERSONIC_CUE";
    if (ext == ".surfaces")                               return "SUPERSONIC_SURFACES";
    // HP13: an animation graph, dropped on the Graph box of the inspector's Animation Graph section.
    if (ext == ".animgraph")                              return "SUPERSONIC_ANIMGRAPH";
    // HU16: a data asset, dropped on an AssetLink field.
    if (ext == ".dataasset")                              return "SUPERSONIC_DATA";
    return nullptr;
}

std::span<const char* const> FileFieldPayloads() {
    static const char* const kPayloads[] = {"SUPERSONIC_DATA", "SUPERSONIC_TEXTURE", "SUPERSONIC_MESH", "SUPERSONIC_AUDIO", "SUPERSONIC_MATERIAL",
                                            "SUPERSONIC_PREFAB", "SUPERSONIC_SCENE", "SUPERSONIC_CUE", "SUPERSONIC_SURFACES",
                                            "SUPERSONIC_ANIMGRAPH"};
    return kPayloads;
}

namespace {

// Icon for a file, by extension. A grid of identical [FILE] tags tells the user
// nothing; a shape per kind is legible at a glance.
const char* iconForFile(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga") return ICON_FA_IMAGE;
    if (ext == ".gltf" || ext == ".glb" || ext == ".obj")                  return ICON_FA_DIAGRAM;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac") return ICON_FA_MUSIC;
    if (ext == ".scene" || ext == ".prefab")                               return ICON_FA_LAYER_GROUP;
    if (ext == ".vert" || ext == ".frag" || ext == ".spv")                 return ICON_FA_CODE;
    if (ext == ".svg")                                                     return ICON_FA_IMAGE;
    if (ext == ".inputmap")                                                return ICON_FA_GEAR;
    if (ext == ".r16" || ext == ".raw")                                    return ICON_FA_MOUNTAIN;
    if (ext == ".dataasset")                                               return ICON_FA_CHART;
    if (ext == ".animgraph")                                               return ICON_FA_PERSON_RUNNING;
    return ICON_FA_FILE;
}

} // namespace


ContentBrowserPanel::ContentBrowserPanel()
    : m_assetsDirectory("assets"), m_currentDirectory("assets") {
    // Best effort only. Creating this relative to the process working directory
    // is why launching from elsewhere used to litter that directory.
    std::error_code ec;
    std::filesystem::create_directories(m_assetsDirectory, ec);
}


std::string ContentBrowserPanel::ConsumeMaterialClick() {
    std::string clicked;
    clicked.swap(m_clickedMaterial);
    return clicked;
}

std::string ContentBrowserPanel::ConsumePrefabClick() {
    std::string clicked;
    clicked.swap(m_clickedPrefab);
    return clicked;
}

std::string ContentBrowserPanel::ConsumeSceneClick() {
    std::string clicked;
    clicked.swap(m_clickedScene);
    return clicked;
}

std::string ContentBrowserPanel::ConsumeInputMapClick() {
    std::string out;
    out.swap(m_clickedInputMap);
    return out;
}

std::string ContentBrowserPanel::ConsumeDataAssetClick() {
    std::string out;
    out.swap(m_clickedDataAsset);
    return out;
}

std::string ContentBrowserPanel::ConsumeTextureClick() {
    std::string out;
    out.swap(m_clickedTexture);
    return out;
}

// Creates assets/materials/Material_N.material, picking the first N that is
// free so repeated clicks do not overwrite each other.
std::string ContentBrowserPanel::createMaterial() {
    if (!m_materials) return {};

    std::error_code ec;
    const std::filesystem::path dir = m_currentDirectory;
    std::filesystem::create_directories(dir, ec);

    for (int index = 0; index < 1000; ++index) {
        const std::filesystem::path candidate =
            dir / ("Material_" + std::to_string(index) + ".material");
        if (std::filesystem::exists(candidate, ec)) continue;

        MaterialAsset asset;
        asset.name = candidate.stem().string();
        if (m_materials->Create(candidate.string(), asset) == MaterialLibrary::kInvalidMaterial) {
            return "Could not create " + candidate.string();
        }
        return {};
    }
    return "Too many materials in this directory.";
}

std::string ContentBrowserPanel::CreateDataAsset(const std::string& type) {
    const DataSchema* schema = DataTypes::Find(type);
    if (schema == nullptr) return "No data type is called '" + type + "'.";

    std::string stem = type;
    for (char& c : stem) {
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
    }

    std::error_code ec;
    std::filesystem::create_directories(m_currentDirectory, ec);
    for (int index = 0; index < 1000; ++index) {
        const std::filesystem::path candidate = m_currentDirectory / (stem + "_" + std::to_string(index) + ".dataasset");
        // The link itself, so that one that points at nothing is not replaced.
        if (std::filesystem::exists(std::filesystem::symlink_status(candidate, ec))) continue;

        AtomicFile file(candidate, true);
        if (file.IsOpen()) file.Stream() << WriteDataAsset(DefaultDataAsset(*schema));
        if (!file.IsOpen() || !file.Commit()) return "Could not create " + candidate.string();
        m_clickedDataAsset = candidate.string();
        return {};
    }
    return "Too many data assets of this type in this directory.";
}

std::string ContentBrowserPanel::OnImGuiRender() {
    std::string status;

    ImGui::Begin("Content Browser");

    if (m_currentDirectory != m_assetsDirectory) {
        if (ImGui::Button("<- Back")) {
            m_currentDirectory = m_currentDirectory.parent_path();
        }
        ImGui::SameLine();
    }

    ImGui::Text("Directory: %s", m_currentDirectory.string().c_str());

    if (m_materials) {
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_PLUS "  New Material")) {
            status = createMaterial();
        }
    }

    // Only where the program has registered a data type: the stock editor registers none and could not edit the file. On a line of
    // its own, since a docked browser is narrow.
    if (const std::vector<std::string> types = DataTypes::Names(); !types.empty()) {
        if (ImGui::Button(ICON_FA_PLUS "  New Data Asset")) ImGui::OpenPopup("##newdataasset");
        if (ImGui::BeginPopup("##newdataasset")) {
            for (const std::string& type : types) {
                if (ImGui::MenuItem(type.c_str())) status = CreateDataAsset(type);
            }
            ImGui::EndPopup();
        }
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    m_filter.Draw("##contentfilter");
    if (!m_filter.IsActive() && !ImGui::IsItemActive()) {
        // A hint in the empty box, so it says what it is for without a label that a
        // narrow panel cuts off.
        const ImVec2 min = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(ImVec2(min.x + 6.0f, min.y + 3.0f),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            "Filter files");
    }

    ImGui::Separator();
    ImGui::Spacing();

    const float padding = 16.0f;
    const float thumbnailSize = 90.0f;
    const float cellSize = thumbnailSize + padding;

    const float panelWidth = ImGui::GetContentRegionAvail().x;
    int columnCount = static_cast<int>(panelWidth / cellSize);
    if (columnCount < 1) columnCount = 1;

    ImGui::Columns(columnCount, nullptr, false);

    // The non-throwing directory_iterator overloads matter here: a removable
    // drive or network share can vanish between the exists() check and the
    // iteration, and an escaping filesystem_error would unwind through an open
    // ImGui window stack and a recording command buffer.
    std::error_code ec;
    if (std::filesystem::exists(m_currentDirectory, ec)) {
        std::filesystem::directory_iterator it(m_currentDirectory, ec);
        if (ec) {
            status = "Cannot read " + m_currentDirectory.string() + ": " + ec.message();
            m_currentDirectory = m_assetsDirectory;
        } else {
            // Stepped with the error_code overload: the range-for increments
            // through the throwing one, so an entry that vanished between two
            // frames, or one the process may not stat, threw
            // filesystem_error out of the middle of the ImGui frame.
            std::vector<std::filesystem::directory_entry> entries;
            for (; it != std::filesystem::directory_iterator() && !ec; it.increment(ec)) {
                entries.push_back(*it);
            }
            ec.clear();

            // Folders first, then by name without regard to case. The operating
            // system hands entries back in whatever order its file system keeps
            // them, which is not alphabetical on most of them and changes when a
            // file is added: tiles jumped about while a folder was being edited.
            const auto lowered = [](const std::filesystem::directory_entry& entry) {
                std::string name = entry.path().filename().string();
                std::transform(name.begin(), name.end(), name.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return name;
            };
            std::error_code statusError;
            std::stable_sort(entries.begin(), entries.end(),
                [&](const std::filesystem::directory_entry& a, const std::filesystem::directory_entry& b) {
                    const bool aDirectory = a.is_directory(statusError);
                    const bool bDirectory = b.is_directory(statusError);
                    if (aDirectory != bDirectory) return aDirectory;
                    return lowered(a) < lowered(b);
                });

            for (const auto& directoryEntry : entries) {
                const auto& path = directoryEntry.path();
                const std::string filenameString = path.filename().string();
                if (m_filter.IsActive() && !m_filter.PassFilter(filenameString.c_str())) continue;

                ImGui::PushID(filenameString.c_str());

                if (directoryEntry.is_directory(ec) && !ec) {
                    ImGui::PushStyleColor(ImGuiCol_Button, Brand::Bg3);
                    if (ImGui::Button((std::string(ICON_FA_FOLDER) + "\n" + filenameString).c_str(), ImVec2(thumbnailSize, thumbnailSize))) {
                        m_currentDirectory /= path.filename();
                    }
                    ImGui::PopStyleColor();
                } else {
                    // A real preview where the file can be decoded, the type
                    // glyph otherwise. A grid of identical tiles told the user
                    // nothing about which texture was which.
                    const ImTextureID preview =
                        m_thumbnails ? m_thumbnails->Get(path) : ImTextureID{0};

                    ImGui::PushStyleColor(ImGuiCol_Button, Brand::Bg2);
                    // Whether the TILE was pressed and hovered, read at the button: by the time the code below runs, the last item is the caption.
                    bool tilePressed = false;
                    if (preview != 0) {
                        const float inset = 12.0f;
                        tilePressed = ImGui::ImageButton("##thumb", preview,
                                                         ImVec2(thumbnailSize - inset, thumbnailSize - inset));
                    } else {
                        tilePressed = ImGui::Button((std::string(iconForFile(path)) + "\n\n" + filenameString).c_str(),
                                                    ImVec2(thumbnailSize, thumbnailSize));
                    }
                    const bool tileHovered = ImGui::IsItemHovered();
                    ImGui::PopStyleColor();

                    // Drag source on the tile, so an asset can be assigned by
                    // pointing at it. Before this the content browser reacted
                    // to exactly two extensions and every other tile was inert:
                    // a .gltf or a .wav could be seen and not used, while the
                    // importer behind it worked and was reachable only from a
                    // hardcoded C++ string.
                    if (const char* payloadType = DragPayloadFor(path)) {
                        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                            const std::string payload = path.string();
                            ImGui::SetDragDropPayload(payloadType, payload.c_str(),
                                                      payload.size() + 1);
                            // What the cursor carries, so a drag over a target
                            // that will not take it is obvious before the drop.
                            ImGui::TextUnformatted(filenameString.c_str());
                            ImGui::EndDragDropSource();
                        }
                    }

                    // The image tile carries no label of its own, so it gets a
                    // caption; the glyph tile already has the name inside it.
                    if (preview != 0) {
                        ImGui::PushStyleColor(ImGuiCol_Text, Brand::TextDim);
                        ImGui::TextWrapped("%s", filenameString.c_str());
                        ImGui::PopStyleColor();
                    }

                    // Clicking a material tile hands the path up to the editor,
                    // which owns the selection. The browser stays ignorant of
                    // what is selected, which is why it can be tested alone.
                    if (path.extension() == ".material" && ImGui::IsItemClicked()) {
                        m_clickedMaterial = path.string();
                    }

                    // Double-click, not single: dropping an entity into the
                    // scene is a bigger action than assigning a material to
                    // the thing you already picked, and a stray click through
                    // the browser should not spawn geometry.
                    // Same gesture as a prefab, and for the same reason:
                    // opening a scene discards unsaved work, so it should not
                    // be one stray click away.
                    if (path.extension() == ".scene") {
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Double-click to open this scene");
                        }
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered()) {
                            m_clickedScene = path.string();
                        }
                    }

                    // A texture opens in the Texture Import panel (S15), which the editor owns, on a single click: it opens a window and changes
                    // nothing until the panel's Apply. A click that was a drag start (the tile is a drag source for a material's slot) is not one.
                    if (AssetDatabase::IsTexturePath(path.string())) {
                        if (tilePressed) m_clickedTexture = path.string();
                        if (tileHovered) ImGui::SetTooltip("Click to edit this texture's import settings");
                    }

                    // An input map opens in the Input Map panel, which the editor owns.
                    if (path.extension() == ".inputmap") {
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Double-click to edit this input map");
                        }
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered()) {
                            m_clickedInputMap = path.string();
                        }
                    }

                    // A data asset opens in the Data Asset panel (HU16). A click that starts a drag onto a reference field is not a double click.
                    if (path.extension() == ".dataasset") {
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Double-click to edit this data asset");
                        }
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered()) {
                            m_clickedDataAsset = path.string();
                        }
                    }

                    if (path.extension() == ".prefab") {
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Double-click to place in the scene");
                        }
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered()) {
                            m_clickedPrefab = path.string();
                        }
                    }
                }
                ec.clear();

                ImGui::NextColumn();
                ImGui::PopID();
            }
        }
    } else {
        ImGui::TextDisabled("Directory not found.");
    }

    ImGui::Columns(1);
    ImGui::End();

    return status;
}

} // namespace Supersonic
