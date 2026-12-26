#pragma once

// Captions for sounds (HU10): which lines of text belong to the clips that are playing. Presentation only: nothing here is saved, hashed, recorded or read by a tick.

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Supersonic {

// One line of a clip's captions: shown from `at` seconds of the clip for `length` seconds (0: to the end of the voice). `key` is a Localisation key (HU4).
struct CaptionEntry {
    double at{0.0};
    double length{0.0};
    std::string key;
};

// What is playing, as the captions see it: a voice's id, the path its clip was read from and where it is in it (the voice clock, AudioEngine::VoicePositionSeconds).
struct CaptionVoice {
    std::uint32_t voice{0};
    std::string path;
    double position{0.0};
};

// The captions of a game's clips, held in the registry context. The file is
//     {"Font": "body", "Captions": {"<clip path or file name>": [ {"At": 0, "For": 2.5, "Key": "caption.hello"} ]}}
// with `At` and `For` in seconds of the clip (both optional, 0). `Font` is optional: the face of the UI font table (core/UIFonts.hpp) the lines are drawn in, as a
// label's `font` names one. A game whose language the default font has no glyphs for needs it.
class CaptionTracks {
public:
    // Replaces the tracks. False, with nothing changed and `error` saying where, for text that is not such a file: the whole file is refused.
    bool Parse(const std::string& text, std::string& error);
    bool Load(const std::string& path, std::string& error);
    void Clear() {
        m_byClip.clear();
        m_font.clear();
    }
    std::size_t Size() const { return m_byClip.size(); }
    // The face the lines are drawn in; empty, and any face that is not built, is the default font.
    const std::string& Font() const { return m_font; }

    // The track of a clip: the one keyed by exactly this path, else the one keyed by its file name; null for a clip with none.
    const std::vector<CaptionEntry>* Find(const std::string& clipPath) const;

private:
    std::map<std::string, std::vector<CaptionEntry>> m_byClip;
    std::string m_font;
};

namespace Captions {

inline constexpr std::size_t kMaxLines = 4;

// The keys to show for these voices: voices in id order (oldest first), each voice's entries whose span holds its position in the file's order, each key once, and
// at most `most` of them, the newest. Pure.
std::vector<std::string> Lines(const CaptionTracks& tracks, std::vector<CaptionVoice> voices, std::size_t most = kMaxLines);

} // namespace Captions

// What the HUD draws this frame, in the registry context: written by AudioSystem::Update when the player's captions are on, drawn by UISystem::Render.
struct ShownCaptions {
    std::vector<std::string> keys;
};

} // namespace Supersonic
