#pragma once

#include <filesystem>
#include <span>
#include <string>

#include "imgui.h"

namespace Supersonic {

class ThumbnailCache;
class MaterialLibrary;

// The drag payload type a file of this name carries when it is dragged out of the content browser, or nullptr for a file nothing accepts. The inspector's boxes accept
// these; declared here so a suite can hold the two to each other (tests/test_surfaces.cpp).
const char* DragPayloadFor(const std::filesystem::path& path);

// The payloads a field that names any project file takes (an AssetLink: the inspector's and the Data Asset panel's).
std::span<const char* const> FileFieldPayloads();

class ContentBrowserPanel {
public:
    ContentBrowserPanel();

    // Non-owning. Null is fine and simply means every file draws as its icon,
    // which is what happens before the editor has a device.
    void SetThumbnails(ThumbnailCache* thumbnails) { m_thumbnails = thumbnails; }
    void SetMaterialLibrary(MaterialLibrary* library) { m_materials = library; }

    // Set when the user clicks a .material tile, consumed by the editor so it
    // can assign the asset to the current selection. The browser deliberately
    // does not know what is selected.
    std::string ConsumeMaterialClick();

    // Same handshake for a double-clicked .prefab. The browser does not
    // instantiate it: that needs the registry and the undo history, neither of
    // which a file browser should know about.
    std::string ConsumePrefabClick();

    // And for a double-clicked .scene. The browser cannot open it either: a
    // load has to be deferred out of the UI build, which is the editor's
    // business, not a file browser's.
    std::string ConsumeSceneClick();

    // And for a double-clicked .inputmap, which the editor opens in its Input Map panel.
    std::string ConsumeInputMapClick();
    // And for a double-clicked .dataasset, which the editor opens in its Data Asset panel (HU16).
    std::string ConsumeDataAssetClick();

    // And for a clicked texture (S15), which the editor shows in its Texture Import panel. One click, not two: it only opens a window of
    // settings, as a click on a material only assigns one, and nothing is changed until Apply.
    std::string ConsumeTextureClick();

    // A new data asset of a registered type (HU16) in the folder the browser is in, `<type>_N.dataasset` with the first free N (a character
    // of the type's name that a file name cannot hold is written as '_'), every field at its default. Nothing is written over. The next
    // ConsumeDataAssetClick() names it, so the editor opens it. Returns what went wrong, empty when nothing did.
    std::string CreateDataAsset(const std::string& type);

    // Returns a non-empty status message when something went wrong, so the
    // editor can show it rather than throwing out of the render loop.
    std::string OnImGuiRender();

private:
    std::string createMaterial();

    // The box above the grid: tiles whose name does not match are not drawn. The
    // hierarchy panel has one; the browser, where a folder of a few hundred files is
    // ordinary, had none (and a comment elsewhere said it did).
    ImGuiTextFilter m_filter;

    std::filesystem::path m_assetsDirectory;
    std::filesystem::path m_currentDirectory;
    ThumbnailCache* m_thumbnails{nullptr};
    MaterialLibrary* m_materials{nullptr};
    std::string m_clickedMaterial;
    std::string m_clickedPrefab;
    std::string m_clickedScene;
    std::string m_clickedInputMap;
    std::string m_clickedDataAsset;
    std::string m_clickedTexture;
};

} // namespace Supersonic
