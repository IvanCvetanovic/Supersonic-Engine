#include "core/Localisation.hpp"

#include <optional>

#include "core/Locale.hpp"

namespace Supersonic {

namespace {

// The accented letter of an ASCII one, all of them in Latin-1 (which the default font has). nullptr: the letter stays.
const char* accented(char c) {
    switch (c) {
        case 'a': return "á";
        case 'c': return "ç";
        case 'e': return "é";
        case 'i': return "í";
        case 'n': return "ñ";
        case 'o': return "ó";
        case 'u': return "ú";
        case 'y': return "ý";
        case 'A': return "Á";
        case 'C': return "Ç";
        case 'E': return "É";
        case 'I': return "Í";
        case 'N': return "Ñ";
        case 'O': return "Ó";
        case 'U': return "Ú";
        case 'Y': return "Ý";
        default: return nullptr;
    }
}

} // namespace

bool Localisation::SetLanguage(std::string_view tag) {
    const std::vector<std::string> supported = m_table.Languages();
    const std::string picked = Locale::Pick(supported, std::string(tag), {});
    if (Locale::LanguageOf(picked) != Locale::LanguageOf(tag)) return false;
    m_language = picked;
    return true;
}

std::string Localisation::Text(std::string_view key, const std::vector<TextArg>& args) const {
    const std::optional<std::string> text = m_table.Template(m_language, key, args);
    if (!text) return std::string(key);
    return StringTable::Format(m_pseudo ? PseudoText(*text) : *text, args);
}

std::string PseudoText(std::string_view text) {
    if (text.empty()) return {};
    std::string out = "[";
    std::size_t letters = 0;   // characters shown, placeholders not counted
    for (std::size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        if ((c == '{' || c == '}') && at + 1 < text.size() && text[at + 1] == c) {
            out += c;
            out += c;
            ++at;
            ++letters;
            continue;
        }
        if (c == '{') {
            const std::size_t close = text.find('}', at + 1);
            if (close != std::string_view::npos) {
                out += text.substr(at, close - at + 1);
                at = close;
                continue;
            }
        }
        if (const char* mapped = accented(c)) out += mapped;
        else out += c;
        // A UTF-8 continuation byte is part of the character before it.
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++letters;
    }
    const std::size_t pad = (letters * 3 + 9) / 10;
    if (pad > 1) out += ' ';
    out.append(pad > 1 ? pad - 1 : pad, '~');
    out += ']';
    return out;
}

} // namespace Supersonic
