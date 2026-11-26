// Minimal streaming JSON writer (output only). Produces UTF-8 text with
// stable key order, which keeps analysis reports diffable.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ps2 {

class JsonWriter {
public:
    void begin_object();
    void end_object();
    void begin_array();
    void end_array();
    void key(std::string_view k);
    void value(std::string_view v);
    void value(const char* v) { value(std::string_view(v)); }
    void value(std::uint64_t v);
    void value(std::int64_t v);
    void value(int v) { value(static_cast<std::int64_t>(v)); }
    void value(unsigned v) { value(static_cast<std::uint64_t>(v)); }
    void value(bool v);
    void null();

    template <typename T>
    void field(std::string_view k, const T& v) { key(k); value(v); }

    const std::string& str() const { return out_; }

private:
    void before_value();
    void write_string(std::string_view v);
    void newline();
    struct Level { bool is_object; bool first; };
    std::vector<Level> stack_;
    bool after_key_ = false;
    std::string out_;
};

} // namespace ps2
