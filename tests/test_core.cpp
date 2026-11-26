#include "test.hpp"

#include "core/byte_reader.hpp"
#include "core/json_writer.hpp"
#include "core/sha256.hpp"

#include <string>
#include <vector>

using namespace ps2;

static std::span<const std::uint8_t> as_bytes(const std::string& s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

TEST_CASE("sha256: FIPS 180-4 test vectors") {
    CHECK_EQ(sha256_hex(as_bytes("")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK_EQ(sha256_hex(as_bytes("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK_EQ(sha256_hex(as_bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
             "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string million(1000000, 'a');
    CHECK_EQ(sha256_hex(as_bytes(million)), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("sha256: incremental updates match one-shot") {
    std::string s(10007, 'x');
    for (std::size_t i = 0; i < s.size(); ++i) s[i] = char(i * 31 + 7);
    Sha256 h;
    for (std::size_t i = 0; i < s.size();) {
        std::size_t n = std::min<std::size_t>(1 + (i % 97), s.size() - i);
        h.update(as_bytes(s.substr(i, n)));
        i += n;
    }
    CHECK_EQ(Sha256::hex(h.finish()), sha256_hex(as_bytes(s)));
}

TEST_CASE("byte_reader: bounds and endianness") {
    std::vector<std::uint8_t> d{1, 2, 3, 4, 5};
    ByteReader r(d);
    CHECK_EQ(r.u32le(0), 0x04030201u);
    CHECK_EQ(r.u32be(1), 0x02030405u);
    CHECK_EQ(r.u16le(3), 0x0504u);
    CHECK_THROWS(FormatError, r.u32le(2));
    CHECK_THROWS(FormatError, r.u8(5));
    CHECK_THROWS(FormatError, r.sub(1, SIZE_MAX));        // overflow-safe
    CHECK_THROWS(FormatError, r.sub(SIZE_MAX, 2));
    CHECK(r.contains(5, 0));
    CHECK(!r.contains(6, 0));
}

TEST_CASE("json_writer: escaping and structure") {
    JsonWriter j;
    j.begin_object();
    j.field("a", "q\"\\\n\x01\xe9");
    j.key("b");
    j.begin_array();
    j.value(std::uint64_t(1));
    j.value(true);
    j.null();
    j.end_array();
    j.key("c");
    j.begin_object();
    j.end_object();
    j.end_object();
    CHECK_EQ(j.str(), "{\n  \"a\": \"q\\\"\\\\\\n\\u0001\\u00e9\",\n  \"b\": [\n    1,\n    true,\n    null\n  ],\n  \"c\": {}\n}");
}

TEST_CASE("json_writer: valid UTF-8 kept, invalid bytes escaped") {
    JsonWriter a;
    a.value("T\xc3\xa9l\xc3\xa9");      // "Télé" in UTF-8
    CHECK_EQ(a.str(), "\"T\xc3\xa9l\xc3\xa9\"");
    JsonWriter b;
    b.value("\xc3");                     // truncated sequence
    CHECK_EQ(b.str(), "\"\\u00c3\"");
    JsonWriter c;
    c.value("\xed\xa0\x80");             // UTF-16 surrogate: invalid
    CHECK_EQ(c.str(), "\"\\u00ed\\u00a0\\u0080\"");
}
