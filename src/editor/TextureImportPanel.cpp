#include "editor/TextureImportPanel.hpp"

#include <filesystem>

#include "imgui.h"

namespace Supersonic {

bool TextureImportPanel::Open(const std::string& assetPath, std::string& error) {
    const std::string path = AssetDatabase::NormalisePath(assetPath);
    if (!AssetDatabase::IsTexturePath(path)) {
        error = path + " is not a texture (.png, .jpg, .jpeg, .tga, .bmp).";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        error = "There is no file " + path + ".";
        return false;
    }

    // What the texture that was open leaves behind: its unapplied edits, set aside under its path (the same path included: it comes straight back below).
    if (!m_path.empty() && Dirty()) m_pending[m_path] = m_edited;

    AssetDatabase::TextureSettings read;
    m_imported = AssetDatabase::ReadTextureSettings(path, read);
    // Not imported: the defaults, which are what an upload of it asks for.
    m_saved = m_imported ? read : AssetDatabase::TextureSettings{};
    m_edited = m_saved;

    // The edits this texture was left with, if it was: the working copy again, beside what the file holds now. Taken out of the set either way, so an apply or a revert
    // cannot leave a stale copy behind it.
    if (const auto kept = m_pending.find(path); kept != m_pending.end()) {
        m_edited = kept->second;
        m_pending.erase(kept);
    }
    m_path = path;
    m_open = true;
    return true;
}

std::string TextureImportPanel::Apply(bool& error) {
    error = false;
    if (!m_open) {
        error = true;
        return "No texture is open.";
    }
    if (!Dirty()) return "Nothing to apply: " + m_path + " already has these settings.";

    if (!AssetDatabase::SetTextureSettings(m_path, m_edited)) {
        error = true;
        // The three ways it says no, so the sentence can name the one that holds.
        if (!m_imported) return m_path + " has no .meta yet: the importer makes it (Import Assets, or start the editor with --import-assets), and then it can be edited here.";
        return "Could not write the .meta of " + m_path + ".";
    }
    m_saved = m_edited;

    if (m_reload) {
        m_reload(m_path);
        return "Applied to " + m_path + "; the texture is read again with them.";
    }
    return "Applied to " + m_path + "; it takes effect the next time the texture is loaded.";
}

std::string TextureImportPanel::OnImGuiRender(bool& error) {
    error = false;
    if (!m_open) return {};

    std::string said;
    bool keepOpen = true;
    ImGui::SetNextWindowSize(ImVec2(420.0f, 260.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Texture Import", &keepOpen)) {
        ImGui::TextWrapped("%s", m_path.c_str());
        if (!m_imported) {
            ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.3f, 1.0f), "Not imported yet: there is no .meta beside this file to edit.");
        }
        ImGui::Separator();

        int filter = m_edited.filter == AssetDatabase::TextureFilter::Nearest ? 1 : 0;
        const char* filters[] = {"Linear", "Nearest"};
        if (ImGui::Combo("Filter", &filter, filters, 2)) {
            m_edited.filter = filter == 1 ? AssetDatabase::TextureFilter::Nearest : AssetDatabase::TextureFilter::Linear;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Nearest keeps a texel a hard square (pixel art); Linear blends neighbours.");
        }

        int wrap = m_edited.wrap == AssetDatabase::TextureWrap::Clamp ? 1 : 0;
        const char* wraps[] = {"Repeat", "Clamp"};
        if (ImGui::Combo("Wrap", &wrap, wraps, 2)) {
            m_edited.wrap = wrap == 1 ? AssetDatabase::TextureWrap::Clamp : AssetDatabase::TextureWrap::Repeat;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Clamp holds the edge texel past the picture; Repeat tiles it.");
        }

        ImGui::Checkbox("Mipmaps", &m_edited.mipmaps);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Off uploads one level: a minified sprite samples its own texels\nand a sheet's cells do not bleed into each other through a mip.");
        }
        ImGui::Indent();
        ImGui::BeginDisabled(!m_edited.mipmaps);
        ImGui::Checkbox("Mipmaps for the HUD too", &m_edited.hudMipmaps);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("A HUD image (a UIImage with this path) is one level unless this is on; then it stays sharp drawn small.\nRefused for Nearest. An atlas drawn by uvMin and uvMax bleeds across its cells in the small levels:\nnothing pads them.");
        }
        ImGui::EndDisabled();
        ImGui::Unindent();
        ImGui::Checkbox("Fix alpha border", &m_edited.fixAlphaBorder);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Gives nearly transparent texels their nearest opaque neighbour's colour,\nso linear filtering at a sprite's edge blends toward the sprite and not toward\nthe black a paint program leaves under alpha 0. Nearest has no bleed to hide.");
        }

        ImGui::Separator();
        if (ImGui::Button("Pixel art")) UsePixelArtPreset();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Nearest, clamped, one mip level, no alpha-border fix. Sets the controls;\nApply writes them.");
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!Dirty());
        if (ImGui::Button("Revert")) Revert();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!Dirty() || !m_imported);
        if (ImGui::Button("Apply")) said = Apply(error);
        ImGui::EndDisabled();
        if (Dirty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("(not applied)");
        }
    }
    ImGui::End();
    if (!keepOpen) m_open = false;
    return said;
}

} // namespace Supersonic
