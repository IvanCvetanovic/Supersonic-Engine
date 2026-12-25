#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "core/StringTable.hpp"

namespace Supersonic {

// What the UI shows a keyed label in (HU4): the tables, the current language and pseudo-localisation. Lives in the registry's context, published by the app when a
// game has tables; a registry without one draws every component's literal text. Presentation only: no simulation code reads it, so a language change does not move
// the state hash or a replay.
class Localisation {
public:
    StringTable& Table() { return m_table; }
    const StringTable& Table() const { return m_table; }

    const std::string& Language() const { return m_language; }

    // Takes the table that answers `tag` (its whole tag, else its language subtag). false, and nothing changes, when there is none.
    bool SetLanguage(std::string_view tag);

    bool Pseudo() const { return m_pseudo; }
    void SetPseudo(bool pseudo) { m_pseudo = pseudo; }

    // The command line chose the language: a saved setting does not change it.
    bool Pinned() const { return m_pinned; }
    void Pin() { m_pinned = true; }

    // The text shown for `key`: the current language's (PseudoText of it when pseudo is on) with the arguments put in, else the key.
    std::string Text(std::string_view key, const std::vector<TextArg>& args) const;

private:
    StringTable m_table;
    std::string m_language{"en"};
    bool m_pseudo{false};
    bool m_pinned{false};
};

// Pseudo-localisation, for looking at layouts: ASCII letters become accented Latin-1 ones (the default font has them), the string grows by 30 percent (rounded up)
// with '~', and it is bracketed so that a clipped end shows. `{...}` placeholders are kept as they are and do not count. "" stays "".
std::string PseudoText(std::string_view text);

} // namespace Supersonic
