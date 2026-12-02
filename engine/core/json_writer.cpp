// FR : Écriture de JSON valide (UTF-8 vérifié) pour les rapports.
#include "core/json_writer.hpp"

#include <cstdint>
#include <cstdio>

namespace ps2 {
namespace {

// Strict UTF-8 validation (no overlongs, no surrogates, max U+10FFFF).
bool is_valid_utf8(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        auto c = static_cast<unsigned char>(s[i]);
        std::size_t n;
        std::uint32_t cp;
        if (c < 0x80) { ++i; continue; }
        if ((c & 0xe0) == 0xc0) { n = 1; cp = c & 0x1f; }
        else if ((c & 0xf0) == 0xe0) { n = 2; cp = c & 0x0f; }
        else if ((c & 0xf8) == 0xf0) { n = 3; cp = c & 0x07; }
        else return false;
        if (n >= s.size() - i) return false; // truncated sequence
        for (std::size_t k = 1; k <= n; ++k) {
            auto cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3f);
        }
        static constexpr std::uint32_t kMin[4] = {0, 0x80, 0x800, 0x10000};
        if (cp < kMin[n] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
        i += n + 1;
    }
    return true;
}

} // namespace

void JsonWriter::newline() {
    out_.push_back('\n');
    out_.append(stack_.size() * 2, ' ');
}

void JsonWriter::before_value() {
    if (after_key_) {
        after_key_ = false;
        return;
    }
    if (!stack_.empty()) {
        if (!stack_.back().first) out_.push_back(',');
        stack_.back().first = false;
        newline();
    }
}

void JsonWriter::begin_object() { before_value(); out_.push_back('{'); stack_.push_back({true, true}); }
void JsonWriter::begin_array() { before_value(); out_.push_back('['); stack_.push_back({false, true}); }

void JsonWriter::end_object() {
    bool empty = stack_.back().first;
    stack_.pop_back();
    if (!empty) newline();
    out_.push_back('}');
}

void JsonWriter::end_array() {
    bool empty = stack_.back().first;
    stack_.pop_back();
    if (!empty) newline();
    out_.push_back(']');
}

void JsonWriter::key(std::string_view k) {
    before_value();
    write_string(k);
    out_.append(": ");
    after_key_ = true;
}

void JsonWriter::value(std::string_view v) {
    before_value();
    write_string(v);
}

void JsonWriter::write_string(std::string_view v) {
    // Strings from disc images are not guaranteed to be UTF-8. Valid UTF-8 is
    // emitted as is; otherwise every byte >= 0x80 is emitted as U+0080..U+00FF
    // (Latin-1 reading), which keeps the output valid JSON and lossless.
    const bool utf8 = is_valid_utf8(v);
    out_.push_back('"');
    for (unsigned char c : v) {
        switch (c) {
        case '"': out_.append("\\\""); break;
        case '\\': out_.append("\\\\"); break;
        case '\n': out_.append("\\n"); break;
        case '\r': out_.append("\\r"); break;
        case '\t': out_.append("\\t"); break;
        default:
            if (c < 0x20 || c == 0x7f || (c >= 0x80 && !utf8)) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out_.append(buf);
            } else {
                out_.push_back(static_cast<char>(c));
            }
        }
    }
    out_.push_back('"');
}

void JsonWriter::value(std::uint64_t v) { before_value(); out_.append(std::to_string(v)); }
void JsonWriter::value(std::int64_t v) { before_value(); out_.append(std::to_string(v)); }
void JsonWriter::value(bool v) { before_value(); out_.append(v ? "true" : "false"); }
void JsonWriter::null() { before_value(); out_.append("null"); }

} // namespace ps2
