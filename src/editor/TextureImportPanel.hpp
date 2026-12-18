#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>

#include "core/AssetDatabase.hpp"

namespace Supersonic {

// The editor's Texture Import panel (S15): one texture's import settings - the filter, the wrap, the mip chain and the alpha-border fix the `.meta`
// beside it asks of its upload - as four controls and a "Pixel art" preset, where before the only way to say "nearest" was a text editor on the
// `.meta`. Clicking an image in the content browser opens it here.
//
// A standalone window like the Input Map panel, and not a section of the Inspector: the Inspector is bound to an entity, and a texture is an
// asset that is in no scene until a material names it.
//
// The model is plain data and plain functions (everything above OnImGuiRender) so that the rules - what Apply refuses, what it hands the app
// to reload, when the preset is the current state - are tests that need no window.
class TextureImportPanel {
public:
    // What to do with a texture whose settings were just written, so that the next draw reads it with them: the app's asset-reload function
    // (SupersonicApp's watcher callback: the texture registry forgets the path, the HUD's image store too). Without one the settings are
    // written and take effect on the next run, which Apply says.
    using ReloadHook = std::function<void(const std::string& assetPath)>;
    void SetReloadHook(ReloadHook hook) { m_reload = std::move(hook); }

    // Shows the panel for `assetPath`, loading what its `.meta` holds. False, with `error`, for a path that is not a texture file; a texture
    // with no `.meta` yet (it was never imported) opens too, as "not imported", and Apply is refused until the importer has made one.
    //
    // EDITS ARE KEPT PER TEXTURE until they are applied or reverted: opening another texture sets the current one's unapplied edits aside, and opening it
    // again (a click on its tile, the same tile that is already open, or the window closed and opened) takes them back, as the working copy, beside what
    // the file holds NOW. Before this a click on another tile dropped the edits without a word.
    bool Open(const std::string& assetPath, std::string& error);
    void Close() { m_open = false; }
    bool IsOpen() const { return m_open; }
    const std::string& Path() const { return m_path; }

    // Whether the texture has a readable `.meta` with an identity, which is what Apply needs.
    bool Imported() const { return m_imported; }

    // The working copy, which the controls edit, and what the file held when it was opened or last written.
    AssetDatabase::TextureSettings& Edited() { return m_edited; }
    const AssetDatabase::TextureSettings& Edited() const { return m_edited; }
    const AssetDatabase::TextureSettings& Saved() const { return m_saved; }
    bool Dirty() const { return !(m_edited == m_saved); }

    // The "Pixel art" preset: sets the working copy, writes nothing.
    void UsePixelArtPreset() { m_edited = AssetDatabase::PixelArtPreset(); }
    // Back to what the file holds.
    void Revert() { m_edited = m_saved; }

    // Writes the working copy to the `.meta` (AssetDatabase::SetTextureSettings: the identity kept, the file replaced whole), then runs the
    // reload hook. Returns the sentence for the status line; `error` is whether it failed. Nothing changed is not a failure and says so.
    std::string Apply(bool& error);

    // The window. Returns a status sentence when something happened (an Apply), and says in `error` whether it was a failure.
    std::string OnImGuiRender(bool& error);

private:
    bool m_open{false};
    bool m_imported{false};
    std::string m_path;
    AssetDatabase::TextureSettings m_saved;
    AssetDatabase::TextureSettings m_edited;
    ReloadHook m_reload;

    // The unapplied edits of the textures that are NOT the one open, by path. An entry is made when another texture is opened over a dirty working copy and is taken
    // (and dropped) when its texture is opened again; edits that equal the file by then are not kept.
    std::map<std::string, AssetDatabase::TextureSettings> m_pending;
};

} // namespace Supersonic
