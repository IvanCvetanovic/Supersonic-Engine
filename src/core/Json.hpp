#pragma once

// A small, self-contained JSON reader/writer.
//
// The scene and prefab serialisers emit JSON, so they need to be able to read
// it back. Deserialize previously slurped the file into a string it never
// looked at, wiped the registry, and fabricated three hardcoded entities while
// reporting success. No JSON library is vendored, and pulling one in for this
// format would be heavier than the ~200 lines below.

#include <algorithm>
#include <cctype>
#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Supersonic::Json {

class Value;
using Object = std::map<std::string, Value>;
using Array = std::vector<Value>;

// One byte, so that the offset below sits beside it without making a Value bigger.
enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

class Value {
public:
    Value() = default;
    explicit Value(bool b) : m_type(Type::Bool), m_bool(b) {}
    explicit Value(double n) : m_type(Type::Number), m_number(n) {}
    explicit Value(std::string s) : m_type(Type::String), m_string(std::move(s)) {}
    explicit Value(Array a) : m_type(Type::Array), m_array(std::move(a)) {}
    explicit Value(Object o) : m_type(Type::Object), m_object(std::move(o)) {}

    Type GetType() const { return m_type; }
    // The byte of the parsed text this value begins at, for a reader that says which line a fault is on (LineOfOffset); 0 for a value
    // built in code.
    std::uint32_t Offset() const { return m_offset; }
    bool IsObject() const { return m_type == Type::Object; }
    bool IsArray() const { return m_type == Type::Array; }
    bool IsNumber() const { return m_type == Type::Number; }
    bool IsString() const { return m_type == Type::String; }
    bool IsBool() const { return m_type == Type::Bool; }

    // Lookups return defaults instead of throwing, so a partially-written or
    // hand-edited scene file degrades field by field rather than all at once.
    bool Has(const std::string& key) const {
        return m_type == Type::Object && m_object.find(key) != m_object.end();
    }

    const Value& operator[](const std::string& key) const {
        static const Value kNull;
        if (m_type != Type::Object) return kNull;
        auto it = m_object.find(key);
        return it == m_object.end() ? kNull : it->second;
    }

    const Array& AsArray() const {
        static const Array kEmpty;
        return m_type == Type::Array ? m_array : kEmpty;
    }

    // Lets a caller enumerate members rather than only ask for ones it already
    // knows the name of, which is what makes "do these two writers emit the
    // same components?" answerable.
    const Object& AsObject() const {
        static const Object kEmpty;
        return m_type == Type::Object ? m_object : kEmpty;
    }

    // The object's keys in the order the document wrote them.
    //
    // Object is a std::map, so AsObject() enumerates alphabetically, and a game
    // that shows its data in file order - a build list, a cost that reads "75
    // wood, 20 food" - showed "20 food, 75 wood" instead. The map stays: every
    // lookup, the serialisers and the codec read it, and nothing that iterates
    // AsObject() moves. The parser records the order beside it, a copy carries
    // it along, and a caller that wants it asks by name.
    //
    // A key the document repeats keeps its FIRST place and its last value,
    // which is what Godot's Dictionary, JavaScript and Python do. Keys the
    // parser never saw - added by Set, or in an object built in code - follow
    // the recorded ones in map order, and a recorded key that is gone is left
    // out, so the answer is always exactly the object's keys. Empty for
    // anything that is not an object.
    std::vector<std::string> OrderedKeys() const {
        std::vector<std::string> keys;
        if (m_type != Type::Object) return keys;

        keys.reserve(m_object.size());
        for (const std::string& key : m_keyOrder) {
            if (m_object.count(key) != 0) keys.push_back(key);
        }

        // The recorded list holds no repeats, so a full count is every key -
        // which is the case for anything straight from the parser.
        if (keys.size() == m_object.size()) return keys;

        std::vector<std::string> recorded(m_keyOrder);
        std::sort(recorded.begin(), recorded.end());
        for (const auto& entry : m_object) {
            if (!std::binary_search(recorded.begin(), recorded.end(), entry.first)) {
                keys.push_back(entry.first);
            }
        }
        return keys;
    }

    double AsNumber(double fallback = 0.0) const {
        return m_type == Type::Number ? m_number : fallback;
    }

    float AsFloat(float fallback = 0.0f) const {
        return m_type == Type::Number ? static_cast<float>(m_number) : fallback;
    }

    std::string AsString(const std::string& fallback = {}) const {
        return m_type == Type::String ? m_string : fallback;
    }

    bool AsBool(bool fallback = false) const {
        return m_type == Type::Bool ? m_bool : fallback;
    }

    // The mutator a migration needs, and it exists for exactly one caller: a migration has to
    // be able to add the key a newer reader expects to a document written
    // before that key existed. Everything else here is built by the parser and
    // read.
    //
    // Turning a non-object into an object rather than refusing: a migration
    // running against a document that is the wrong shape has bigger problems
    // than this, and silently doing nothing is the failure mode that would be
    // discovered in whatever the migration was supposed to fix.
    void Set(const std::string& key, Value value) {
        if (m_type != Type::Object) {
            m_type = Type::Object;
            m_object.clear();
            m_keyOrder.clear();
        }
        m_object.insert_or_assign(key, std::move(value));
    }

    // Moves a member out and leaves the object without it; null for a member that is not there or a value that is not an object. It exists for the one reader that holds a tree
    // worth megabytes (a save slot's Snapshot) and must not copy it: a copy of a tree is the largest allocation a restore makes. The recorded key order keeps the name, and
    // OrderedKeys leaves out a recorded key that is gone.
    Value Take(const std::string& key) {
        if (m_type != Type::Object) return Value{};
        const auto it = m_object.find(key);
        if (it == m_object.end()) return Value{};
        Value taken = std::move(it->second);
        m_object.erase(it);
        return taken;
    }

private:
    friend class Parser;

    Type m_type{Type::Null};
    bool m_bool{false};
    std::uint32_t m_offset{0};
    double m_number{0.0};
    std::string m_string;
    Array m_array;
    Object m_object;

    // Document order for OrderedKeys, written only by the parser, each key
    // once however often the document repeated it.
    std::vector<std::string> m_keyOrder;
};

// Escapes a string for embedding in JSON. Entity tags are free-form user text;
// writing them raw produced unparseable files the moment someone used a quote,
// and allowed a crafted tag to inject document structure.
// The text strtod is handed for a JSON number, given the decimal point the C
// locale uses. JSON's point is always '.', while strtod reads the one LC_NUMERIC
// names: a game that calls setlocale(LC_NUMERIC, "de_DE") - for a number it
// formats for a player - made "1.5" parse as 1, silently, in every scene, material
// and prefab loaded afterwards. Putting the locale's own point in the token makes
// strtod read the whole number, whatever the locale. A no-op in the C locale, which
// is every run that was already working.
inline std::string NumberTextForStrtod(std::string token, const char* decimalPoint) {
    if (decimalPoint == nullptr || decimalPoint[0] == '\0') return token;
    if (decimalPoint[0] == '.' && decimalPoint[1] == '\0') return token;
    const size_t dot = token.find('.');
    if (dot != std::string::npos) token.replace(dot, 1, decimalPoint);
    return token;
}

inline std::string Escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (const char c : in) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[(c >> 4) & 0xF];
                    out += hex[c & 0xF];
                } else {
                    out += c;
                }
        }
    }
    return out;
}

class Parser {
public:
    // `refuseRepeatedKeys` makes an object that says a key twice a parse error naming the key, for a reader whose file format has
    // no use for the last-one-wins rule (a controls file, where the repeat is a typo). Off, a repeat keeps its first place and its
    // last value, as it always has.
    explicit Parser(const std::string& text, bool refuseRepeatedKeys = false) : m_text(text), m_refuseRepeatedKeys(refuseRepeatedKeys) {}

    // A temporary would dangle: m_text is a reference, so `Parser(read(path))`
    // parses a string that no longer exists. It does not crash - it fails on
    // the first character and reports a perfectly good document as malformed,
    // which is a long way from the constructor. Deleted so the compiler says
    // so instead.
    explicit Parser(std::string&&, bool = false) = delete;

    // Nesting deeper than this is refused rather than recursed into.
    //
    // parseValue, parseObject and parseArray are mutual recursion with no
    // limit, so roughly two kilobytes of '[' was enough to exhaust the stack
    // and take the process down *inside* Json::Parse - which is precisely what
    // SceneSerializer's non-destructive design exists to survive. It reads the
    // whole file, parses it, and only then touches the registry, so that a bad
    // scene leaves the open one intact. A stack overflow during the parse
    // defeats that by killing the process instead of returning false.
    //
    // The limit is enforced while parsing rather than checked afterwards,
    // because Value's destructor recurses too: a tree deep enough to overflow
    // on the way in would also overflow being freed.
    static constexpr int kMaxDepth = 64;

    bool Parse(Value& out) {
        // A UTF-8 byte order mark, which Notepad and PowerShell's Set-Content
        // -Encoding UTF8 put at the front of a file they save. It is not part
        // of the document; it failed as "invalid number at offset 0", so a
        // scene hand-edited on Windows would not open.
        if (m_text.size() >= 3 && static_cast<unsigned char>(m_text[0]) == 0xEF &&
            static_cast<unsigned char>(m_text[1]) == 0xBB &&
            static_cast<unsigned char>(m_text[2]) == 0xBF) {
            m_pos = 3;
        }
        skipWhitespace();
        if (!parseValue(out)) return false;
        skipWhitespace();

        // Trailing content is a malformed document, not a parsed one. Without
        // this, "{...} garbage" returned the leading object and reported
        // success, so a truncated-then-appended file loaded as though it were
        // whole.
        if (m_pos != m_text.size()) return fail("trailing content after the top-level value");
        return true;
    }

    const std::string& Error() const { return m_error; }
    // Error() without its " at offset N", and that N: for a reader that says a line instead.
    const std::string& ErrorWhy() const { return m_why; }
    size_t ErrorOffset() const { return m_errorOffset; }

private:
    void skipWhitespace() {
        while (m_pos < m_text.size() && std::isspace(static_cast<unsigned char>(m_text[m_pos]))) ++m_pos;
    }

    bool fail(const std::string& why) {
        if (m_error.empty()) {
            m_error = why + " at offset " + std::to_string(m_pos);
            m_why = why;
            m_errorOffset = m_pos;
        }
        return false;
    }

    bool parseValue(Value& out) {
        skipWhitespace();
        const size_t start = m_pos;
        if (!parseValueHere(out)) return false;
        out.m_offset = static_cast<std::uint32_t>(std::min<size_t>(start, 0xFFFFFFFFu));
        return true;
    }

    bool parseValueHere(Value& out) {
        if (m_pos >= m_text.size()) return fail("unexpected end of input");

        // Every nested value goes through here, so this is the one place the
        // depth has to be counted.
        const DepthGuard guard(*this);
        if (m_depth > kMaxDepth) return fail("nesting deeper than 64 levels");

        switch (m_text[m_pos]) {
            case '{': return parseObject(out);
            case '[': return parseArray(out);
            case '"': {
                std::string s;
                if (!parseString(s)) return false;
                out = Value(std::move(s));
                return true;
            }
            case 't':
                if (m_text.compare(m_pos, 4, "true") == 0) { m_pos += 4; out = Value(true); return true; }
                return fail("invalid literal");
            case 'f':
                if (m_text.compare(m_pos, 5, "false") == 0) { m_pos += 5; out = Value(false); return true; }
                return fail("invalid literal");
            case 'n':
                if (m_text.compare(m_pos, 4, "null") == 0) { m_pos += 4; out = Value(); return true; }
                return fail("invalid literal");
            default:
                return parseNumber(out);
        }
    }

    bool parseObject(Value& out) {
        ++m_pos; // '{'
        Object obj;
        std::vector<std::string> order;
        skipWhitespace();
        if (m_pos < m_text.size() && m_text[m_pos] == '}') { ++m_pos; out = Value(std::move(obj)); return true; }

        while (true) {
            skipWhitespace();
            std::string key;
            if (!parseString(key)) return false;
            skipWhitespace();
            if (m_pos >= m_text.size() || m_text[m_pos] != ':') return fail("expected ':'");
            ++m_pos;

            Value value;
            if (!parseValue(value)) return false;
            // insert_or_assign, not emplace: std::map::emplace keeps the
            // FIRST value for a duplicate key and silently drops the second,
            // so a hand-edited scene with a repeated key loaded as whichever
            // copy happened to come first.
            //
            // The ORDER is the first copy's, though: a repeat replaces the
            // value where it already stands rather than moving it to the end.
            if (m_refuseRepeatedKeys && obj.find(key) != obj.end()) {
                return fail("the key \"" + key + "\" is given twice in one object");
            }
            const auto [slot, inserted] = obj.insert_or_assign(std::move(key), std::move(value));
            if (inserted) order.push_back(slot->first);

            skipWhitespace();
            if (m_pos >= m_text.size()) return fail("unterminated object");
            if (m_text[m_pos] == ',') { ++m_pos; continue; }
            if (m_text[m_pos] == '}') { ++m_pos; break; }
            return fail("expected ',' or '}'");
        }

        out = Value(std::move(obj));
        out.m_keyOrder = std::move(order);
        return true;
    }

    bool parseArray(Value& out) {
        ++m_pos; // '['
        Array arr;
        skipWhitespace();
        if (m_pos < m_text.size() && m_text[m_pos] == ']') { ++m_pos; out = Value(std::move(arr)); return true; }

        while (true) {
            Value value;
            if (!parseValue(value)) return false;
            arr.push_back(std::move(value));

            skipWhitespace();
            if (m_pos >= m_text.size()) return fail("unterminated array");
            if (m_text[m_pos] == ',') { ++m_pos; continue; }
            if (m_text[m_pos] == ']') { ++m_pos; break; }
            return fail("expected ',' or ']'");
        }

        out = Value(std::move(arr));
        return true;
    }

    bool parseString(std::string& out) {
        if (m_pos >= m_text.size() || m_text[m_pos] != '"') return fail("expected string");
        ++m_pos;

        out.clear();
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }

            if (m_pos >= m_text.size()) return fail("unterminated escape");
            const char esc = m_text[m_pos++];
            switch (esc) {
                case '"':  out += '"';  break;
                case '\\': out += '\\'; break;
                case '/':  out += '/';  break;
                case 'b':  out += '\b'; break;
                case 'f':  out += '\f'; break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                case 'u': {
                    unsigned code = 0;
                    if (!readHex4(code)) return false;
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        // A high half takes the low half that follows it, as one character. With none (or a different escape) after it, it is not a character at all: the
                        // replacement character, and what follows is read as itself. These used to be written as two three-byte halves (CESU-8), which is not UTF-8.
                        unsigned low = 0;
                        const size_t resume = m_pos;
                        if (m_pos + 1 < m_text.size() && m_text[m_pos] == '\\' && m_text[m_pos + 1] == 'u') {
                            m_pos += 2;
                            if (!readHex4(low)) return false;
                        }
                        if (low >= 0xDC00 && low <= 0xDFFF) {
                            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                        } else {
                            m_pos = resume;
                            code = 0xFFFD;
                        }
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        code = 0xFFFD;
                    }
                    if (code < 0x80) {
                        out += static_cast<char>(code);
                    } else if (code < 0x800) {
                        out += static_cast<char>(0xC0 | (code >> 6));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    } else if (code < 0x10000) {
                        out += static_cast<char>(0xE0 | (code >> 12));
                        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    } else {
                        out += static_cast<char>(0xF0 | (code >> 18));
                        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
                        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    }
                    break;
                }
                default: return fail("unknown escape");
            }
        }
        return fail("unterminated string");
    }

    // Exactly four hex digits at the cursor, or a failure that says which. (strtoul stopped at the first character that was not a digit and read "\\u12G4" as 0x12, and
    // "\\u-001" as a number it made up.)
    bool readHex4(unsigned& code) {
        if (m_pos + 4 > m_text.size()) return fail("truncated \\u escape");
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_text[m_pos + static_cast<size_t>(i)];
            unsigned digit = 0;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A') + 10;
            else return fail("invalid \\u escape");
            value = value * 16 + digit;
        }
        m_pos += 4;
        code = value;
        return true;
    }

    bool parseNumber(Value& out) {
        const size_t start = m_pos;
        if (m_pos < m_text.size() && (m_text[m_pos] == '-' || m_text[m_pos] == '+')) ++m_pos;
        bool anyDigits = false;
        while (m_pos < m_text.size() &&
               (std::isdigit(static_cast<unsigned char>(m_text[m_pos])) ||
                m_text[m_pos] == '.' || m_text[m_pos] == 'e' || m_text[m_pos] == 'E' ||
                ((m_text[m_pos] == '+' || m_text[m_pos] == '-') &&
                 (m_text[m_pos - 1] == 'e' || m_text[m_pos - 1] == 'E')))) {
            if (std::isdigit(static_cast<unsigned char>(m_text[m_pos]))) anyDigits = true;
            ++m_pos;
        }
        if (!anyDigits) return fail("invalid number");

        const std::string token = NumberTextForStrtod(
            m_text.substr(start, m_pos - start), std::localeconv()->decimal_point);
        out = Value(std::strtod(token.c_str(), nullptr));
        return true;
    }

    struct DepthGuard {
        explicit DepthGuard(Parser& parser) : m_parser(parser) { ++m_parser.m_depth; }
        ~DepthGuard() { --m_parser.m_depth; }
        Parser& m_parser;
    };

    const std::string& m_text;
    bool m_refuseRepeatedKeys{false};
    size_t m_pos{0};
    int m_depth{0};
    std::string m_error;
    std::string m_why;
    size_t m_errorOffset{0};
};

// The line (from 1) of the byte at `offset`, counting '\n's.
inline int LineOfOffset(const std::string& text, size_t offset) {
    const size_t end = std::min(offset, text.size());
    return 1 + static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(end), '\n'));
}

inline bool Parse(const std::string& text, Value& out, std::string& error) {
    Parser parser(text);
    if (parser.Parse(out)) return true;
    error = parser.Error();
    return false;
}

// Parse, except that an object saying a key twice is an error ("the key "Version" is given twice in one object at offset 31"). For a
// format that is read from a file a person edits and has no meaning for the repeat: Parse's last-one-wins is what lets {"Version": 99,
// "Version": 1} read as version 1.
inline bool ParseStrict(const std::string& text, Value& out, std::string& error) {
    Parser parser(text, true);
    if (parser.Parse(out)) return true;
    error = parser.Error();
    return false;
}

} // namespace Supersonic::Json
