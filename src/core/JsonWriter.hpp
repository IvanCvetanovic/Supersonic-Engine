#pragma once

// A streaming JSON writer, the counterpart of Json.hpp's reader (S20).
//
// Every writer in the engine so far builds its document with string concatenation: the scene, prefab and material
// serialisers, the input map's writer and the recording's header each carry their own copy of "quote it, escape it, put a
// comma between". That is tolerable for a format the engine alone reads. A player's settings file is read back after a
// person has edited it, after a crash and after an update, and a writer that can produce a document the reader refuses
// (a non-finite number, a comma where the locale's decimal point is, a key written twice, nesting past the parser's limit)
// turns a player's volume slider into a file that never loads again. This writer cannot produce such a document: misuse is
// recorded, not written.
//
// The contract, each line held by tests/test_json.cpp:
//   - It never throws. A call that cannot be honoured (a value where a key is due, an End that closes nothing, a key
//     written twice in one object, nesting past kMaxDepth, a second top-level value) sets Ok() false, keeps the FIRST
//     reason in Error() and makes every later call a no-op, so the text is never a half-truth with the mistake in the middle.
//   - Take() returns the document only when Ok() and complete (one value, everything closed); otherwise it returns an empty
//     string and Error() says why, and the writer stays failed. A document taken clears the writer for the next.
//   - A number is the shortest text that reads back as exactly the same double (a float from Float(): the same float), and
//     always uses '.', whatever LC_NUMERIC says. A non-finite number is written as null, because the parser has no literal for
//     it and a document that does not parse is worse than a missing value. A whole number below 1e15 is written without an
//     exponent ("100000", not "1e+05"). -0 stays "-0".
//   - Nesting is held to Json::Parser::kMaxDepth, counted as the parser counts it (a value inside k open containers is at
//     depth k + 1), so anything written here parses.
//   - Tree() writes a parsed Json::Value in its OrderedKeys order, so a file read and written back keeps the order its
//     author chose.
//   - Integers past 2^53 are written exactly, and read back as the nearest double: the parser's numbers are doubles.

#include "core/Json.hpp"

#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

#if __has_include(<version>)
#include <version>
#endif

namespace Supersonic::Json {

namespace detail {

// The text of a whole number, for a double or float that holds one below 1e15: no exponent, no point.
inline std::string WholeNumberText(long long whole, bool negativeZero) {
    if (whole == 0 && negativeZero) return "-0";
    return std::to_string(whole);
}

// The shortest text of `value` that strtod reads back as exactly `value`, found by printf with a rising precision, for a standard
// library without std::to_chars for floating point (libc++ before 14, Apple's before macOS 13.3). printf writes the locale's
// decimal point, so the point is put back to '.', and strtod reads in the same locale, so the round trip is checked in it.
// Compiled everywhere and held by test_json on the machine that has to_chars too.
template <typename Float>
std::string PrintfNumberText(Float value, int maxDigits) {
    char text[48];
    for (int digits = 1; digits <= maxDigits; ++digits) {
        std::snprintf(text, sizeof text, "%.*g", digits, static_cast<double>(value));
        const Float back = sizeof(Float) == sizeof(float) ? static_cast<Float>(std::strtof(text, nullptr))
                                                          : static_cast<Float>(std::strtod(text, nullptr));
        if (back == value) break;
    }
    std::string result = text;
    const char* point = std::localeconv()->decimal_point;
    if (point != nullptr && point[0] != '\0' && !(point[0] == '.' && point[1] == '\0')) {
        const size_t at = result.find(point);
        if (at != std::string::npos) result.replace(at, std::char_traits<char>::length(point), ".");
    }
    return result;
}

template <typename Float>
std::string ShortestText(Float value, int maxDigits) {
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    (void)maxDigits;
    char text[64];
    const auto result = std::to_chars(text, text + sizeof text, value);
    return std::string(text, result.ptr);
#else
    return PrintfNumberText(value, maxDigits);
#endif
}

template <typename Float>
std::string NumberTextOf(Float value, int maxDigits) {
    if (!std::isfinite(value)) return "null";
    if (value == std::trunc(value) && std::fabs(value) < static_cast<Float>(1e15)) {
        return WholeNumberText(static_cast<long long>(value), std::signbit(value));
    }
    return ShortestText(value, maxDigits);
}

} // namespace detail

// The text Number() writes for `value`; public for a caller that builds a line by hand and wants the same digits.
inline std::string NumberText(double value) { return detail::NumberTextOf<double>(value, 17); }
inline std::string FloatText(float value) { return detail::NumberTextOf<float>(value, 9); }

class Writer {
public:
    enum class Layout { Lines, Inline };

    // `pretty`: two spaces a level, one member a line, a newline at the end; arrays of scalars on one line when asked for
    // (Layout::Inline). Off: no whitespace at all.
    explicit Writer(bool pretty = true) : m_pretty(pretty) {}

    Writer& BeginObject() { return open(true, Layout::Lines); }
    Writer& EndObject() { return close(true); }
    Writer& BeginArray(Layout layout = Layout::Lines) { return open(false, layout); }
    Writer& EndArray() { return close(false); }

    // The name of the next member of the enclosing object. A name already written in that object is refused.
    Writer& Key(const std::string& name) {
        if (!m_error.empty()) return *this;
        if (m_frames.empty() || !m_frames.back().object) return fail("a key outside an object");
        Frame& frame = m_frames.back();
        if (frame.keyPending) return fail("a key written where the value of \"" + frame.pendingName + "\" is due");
        if (!frame.names.insert(name).second) return fail("the key \"" + name + "\" written twice in one object");
        if (frame.count > 0) m_text += ',';
        newline(m_frames.size());
        m_text += '"';
        m_text += Escape(name);
        m_text += m_pretty ? "\": " : "\":";
        frame.keyPending = true;
        frame.pendingName = name;
        return *this;
    }

    Writer& String(const std::string& value) {
        if (!beginValue(false)) return *this;
        m_text += '"';
        m_text += Escape(value);
        m_text += '"';
        return endValue();
    }
    Writer& Number(double value) { return scalar(NumberText(value)); }
    Writer& Float(float value) { return scalar(FloatText(value)); }
    Writer& Int(long long value) { return scalar(std::to_string(value)); }
    Writer& Bool(bool value) { return scalar(value ? "true" : "false"); }
    Writer& Null() { return scalar("null"); }

    // A parsed value, its objects' members in OrderedKeys order and an array of scalars on one line.
    Writer& Tree(const Value& value) {
        switch (value.GetType()) {
            case Type::Null: return Null();
            case Type::Bool: return Bool(value.AsBool());
            case Type::Number: return Number(value.AsNumber());
            case Type::String: return String(value.AsString());
            case Type::Array: {
                bool scalars = true;
                for (const Value& item : value.AsArray()) scalars = scalars && item.GetType() != Type::Array && item.GetType() != Type::Object;
                BeginArray(scalars ? Layout::Inline : Layout::Lines);
                for (const Value& item : value.AsArray()) {
                    if (!m_error.empty()) break;
                    Tree(item);
                }
                return EndArray();
            }
            case Type::Object: {
                BeginObject();
                for (const std::string& key : value.OrderedKeys()) {
                    if (!m_error.empty()) break;
                    Key(key);
                    Tree(value[key]);
                }
                return EndObject();
            }
        }
        return *this;
    }

    bool Ok() const { return m_error.empty(); }
    // One value written and everything closed.
    bool Complete() const { return m_error.empty() && m_frames.empty() && m_rootDone; }
    const std::string& Error() const { return m_error; }

    // The document, or "" with Error() saying why it is not one (the writer then stays failed: build a new one). A document taken
    // clears the writer, which is ready for the next.
    std::string Take() {
        if (m_error.empty() && !Complete()) {
            fail(m_frames.empty() ? "no value was written" : "the document is not finished: " + std::to_string(m_frames.size()) + " container(s) still open");
        }
        if (!m_error.empty()) return {};
        std::string text = std::move(m_text);
        if (m_pretty) text += '\n';
        m_text.clear();
        m_frames.clear();
        m_rootDone = false;
        return text;
    }

private:
    struct Frame {
        bool object{false};
        bool inlineArray{false};
        int count{0};
        bool keyPending{false};
        std::string pendingName;
        std::set<std::string> names;
    };

    Writer& fail(const std::string& why) {
        if (m_error.empty()) m_error = why;
        return *this;
    }

    void newline(size_t depth) {
        if (!m_pretty) return;
        m_text += '\n';
        m_text.append(depth * 2, ' ');
    }

    // The checks and the separator every value shares; false when the value cannot be written.
    bool beginValue(bool container) {
        if (!m_error.empty()) return false;
        if (m_frames.empty()) {
            if (m_rootDone) { fail("a second top-level value"); return false; }
        } else {
            Frame& frame = m_frames.back();
            if (frame.object) {
                if (!frame.keyPending) { fail("a value in an object with no key before it"); return false; }
            } else {
                if (container && frame.inlineArray) { fail("a container inside an array written on one line"); return false; }
                if (frame.count > 0) m_text += ',';
                if (frame.inlineArray) {
                    if (frame.count > 0 && m_pretty) m_text += ' ';
                } else {
                    newline(m_frames.size());
                }
            }
        }
        // The parser's count: a value inside k open containers is at depth k + 1, and past 64 it refuses.
        if (static_cast<int>(m_frames.size()) >= Parser::kMaxDepth) {
            fail("nesting deeper than " + std::to_string(Parser::kMaxDepth) + " levels");
            return false;
        }
        return true;
    }

    Writer& endValue() {
        if (m_frames.empty()) {
            m_rootDone = true;
            return *this;
        }
        Frame& frame = m_frames.back();
        ++frame.count;
        frame.keyPending = false;
        return *this;
    }

    Writer& scalar(const std::string& text) {
        if (!beginValue(false)) return *this;
        m_text += text;
        return endValue();
    }

    Writer& open(bool object, Layout layout) {
        if (!beginValue(true)) return *this;
        m_text += object ? '{' : '[';
        Frame frame;
        frame.object = object;
        frame.inlineArray = !object && layout == Layout::Inline;
        m_frames.push_back(std::move(frame));
        return *this;
    }

    Writer& close(bool object) {
        if (!m_error.empty()) return *this;
        if (m_frames.empty()) return fail(object ? "EndObject with nothing open" : "EndArray with nothing open");
        if (m_frames.back().object != object) return fail(object ? "EndObject closes an array" : "EndArray closes an object");
        if (m_frames.back().keyPending) return fail("the object is closed with the key \"" + m_frames.back().pendingName + "\" still waiting for its value");
        const Frame frame = std::move(m_frames.back());
        m_frames.pop_back();
        if (frame.count > 0 && !frame.inlineArray) newline(m_frames.size());
        m_text += object ? '}' : ']';
        return endValue();
    }

    bool m_pretty{true};
    std::string m_text;
    std::vector<Frame> m_frames;
    bool m_rootDone{false};
    std::string m_error;
};

} // namespace Supersonic::Json
