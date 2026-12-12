// FR : Tests des formats médias de DBZ Studio (ADX, WAV, FLAC, MD5 ; SFD et conteneurs plus tard) : allers-retours, erreurs, fichiers réels des ISO.
// DBZ Studio media formats, no Qt: ADX encode -> decode (SNR bound, header
// fields exact, loops), WAV and FLAC round trips (bit exact), MD5 vectors,
// malformed input (truncations, random mutations: no crash under the
// sanitizers). With DBZ_MEDIA_TEST_ISOS set (';'-separated ISO paths, PS2
// or GameCube, read only), every ADX of every disc is decoded and its
// sample count compared with its header; looped music is re-encoded with
// its header kept and the header compared byte for byte.
extern "C" {
#include "adx_codec.h"
#include "flac_codec.h"
#include "media_pcm.h"
#include "wav_io.h"
}

#include "formats/afs.hpp"
#include "iso/iso9660.hpp"
#include "platform/file.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <random>
#include <string>
#include <vector>

static int checks, failures;
#define CHECK(c)                                                                                                                                     \
    do {                                                                                                                                             \
        ++checks;                                                                                                                                    \
        if (!(c)) {                                                                                                                                  \
            ++failures;                                                                                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                                                 \
        }                                                                                                                                            \
    } while (0)

static std::vector<int16_t> music(uint32_t frames, uint32_t ch, uint32_t rate, unsigned seed) {
    std::vector<int16_t> v(static_cast<size_t>(frames) * ch);
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 300.0);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint32_t c = 0; c < ch; ++c) {
            double t = static_cast<double>(i) / rate;
            double env = 0.5 + 0.5 * std::sin(2 * M_PI * 0.7 * t);
            double s = 9000 * std::sin(2 * M_PI * (220.0 + 110.0 * c) * t) + 5000 * env * std::sin(2 * M_PI * 1375.0 * t) +
                       2500 * std::sin(2 * M_PI * 4100.0 * t) + noise(rng);
            v[static_cast<size_t>(i) * ch + c] = static_cast<int16_t>(std::lround(std::max(-32768.0, std::min(32767.0, s))));
        }
    return v;
}

static double snr(const int16_t* a, const int16_t* b, size_t n) {
    double sig = 0, err = 0;
    for (size_t i = 0; i < n; ++i) {
        sig += static_cast<double>(a[i]) * a[i];
        double d = static_cast<double>(a[i]) - b[i];
        err += d * d;
    }
    return err == 0 ? 200.0 : 10.0 * std::log10(sig / err);
}

static std::string hex(const uint8_t* p, size_t n) {
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(b, sizeof b, "%02x", p[i]);
        s += b;
    }
    return s;
}

static void test_md5() {
    MediaMd5 m;
    uint8_t out[16];
    media_md5_init(&m);
    media_md5_final(&m, out);
    CHECK(hex(out, 16) == "d41d8cd98f00b204e9800998ecf8427e");
    media_md5_init(&m);
    media_md5_update(&m, "abc", 3);
    media_md5_final(&m, out);
    CHECK(hex(out, 16) == "900150983cd24fb0d6963f7d28e17f72");
    const char* q = "12345678901234567890123456789012345678901234567890123456789012345678901234567890";
    media_md5_init(&m);
    for (size_t i = 0; i < std::strlen(q); i += 7) media_md5_update(&m, q + i, std::min<size_t>(7, std::strlen(q) - i));
    media_md5_final(&m, out);
    CHECK(hex(out, 16) == "57edf4a22be3c955ac49da2e2107b67a");
}

static void test_adx_roundtrip(uint32_t ch, uint32_t rate, uint8_t version, uint32_t frames) {
    auto pcm = music(frames, ch, rate, ch * 7 + version);
    AdxEncodeParams p{};
    p.rate = rate;
    p.channels = static_cast<uint8_t>(ch);
    p.version = version;
    uint8_t* enc = nullptr;
    size_t size = 0;
    CHECK(adx_encode(pcm.data(), frames, &p, &enc, &size) == ADX_OK);
    AdxHeader h;
    CHECK(adx_parse(enc, size, &h) == ADX_OK);
    CHECK(h.encoding == 3 && h.block_size == 18 && h.sample_bits == 4);
    CHECK(h.channels == ch && h.rate == rate && h.total_samples == frames && h.version == version && h.highpass == 500);
    CHECK(!h.loop);
    CHECK(size == h.data_offset + (frames + 31) / 32 * 18 * ch + 18);
    std::vector<int16_t> dec(static_cast<size_t>(frames) * ch);
    CHECK(adx_decode(&h, enc, size, dec.data()) == frames);
    double s = snr(pcm.data(), dec.data(), dec.size());
    std::printf("  ADX %u ch %u Hz v%u: SNR %.1f dB, %zu bytes\n", ch, rate, version, s, size);
    CHECK(s > 20.0);
    // decoding the decoded sound again loses little more (stable encoder)
    uint8_t* enc2 = nullptr;
    size_t size2 = 0;
    p.keep = &h;
    CHECK(adx_encode(dec.data(), frames, &p, &enc2, &size2) == ADX_OK);
    CHECK(size2 == size && std::memcmp(enc, enc2, h.data_offset) == 0);
    std::free(enc);
    std::free(enc2);
}

static void test_adx_loop() {
    const uint32_t rate = 48000, ch = 2, frames = 100000, ls = 12345, le = 90001;
    auto pcm = music(frames, ch, rate, 3);
    for (uint8_t version : {uint8_t(3), uint8_t(4)}) {
        AdxEncodeParams p{};
        p.rate = rate;
        p.channels = ch;
        p.version = version;
        p.loop = 1;
        p.loop_start = ls;
        p.loop_end = le;
        uint8_t* enc = nullptr;
        size_t size = 0;
        CHECK(adx_encode(pcm.data(), frames, &p, &enc, &size) == ADX_OK);
        AdxHeader h;
        CHECK(adx_parse(enc, size, &h) == ADX_OK);
        const uint32_t pad = 32 - ls % 32;
        CHECK(h.has_loop_info && h.loop && h.loop_padding == pad);
        CHECK(h.loop_start == ls + pad && h.loop_end == le + pad && h.total_samples == frames + pad);
        CHECK(h.loop_start % 32 == 0);
        CHECK(h.loop_start_byte == h.data_offset + h.loop_start / 32 * 36);
        CHECK(h.loop_start_byte % 2048 == 0); // as CRI's encoder
        CHECK(h.loop_end_byte == h.data_offset + (h.loop_end + 31) / 32 * 36);
        std::vector<int16_t> dec(static_cast<size_t>(h.total_samples) * ch);
        CHECK(adx_decode(&h, enc, size, dec.data()) == h.total_samples);
        CHECK(dec[0] == 0 && dec[static_cast<size_t>(pad - 1) * ch] == 0); // silent padding
        CHECK(snr(pcm.data(), dec.data() + static_cast<size_t>(pad) * ch, static_cast<size_t>(frames) * ch) > 20.0);
        std::free(enc);
    }
}

static std::vector<uint8_t> tiny_adx() {
    auto pcm = music(2000, 1, 24000, 9);
    AdxEncodeParams p{};
    p.rate = 24000;
    p.channels = 1;
    uint8_t* enc = nullptr;
    size_t size = 0;
    adx_encode(pcm.data(), 2000, &p, &enc, &size);
    std::vector<uint8_t> v(enc, enc + size);
    std::free(enc);
    return v;
}

static void test_adx_errors() {
    auto v = tiny_adx();
    AdxHeader h;
    CHECK(adx_parse(v.data(), 10, &h) == ADX_ERR_SHORT);
    auto w = v;
    w[0] = 0x81;
    CHECK(adx_parse(w.data(), w.size(), &h) == ADX_ERR_MAGIC);
    w = v;
    w[0x1A] = 'x'; // "(c)CRI" broken
    CHECK(adx_parse(w.data(), w.size(), &h) == ADX_ERR_MAGIC);
    w = v;
    w[4] = 0x10;
    CHECK(adx_parse(w.data(), w.size(), &h) == ADX_ERR_AHX);
    w = v;
    w[0x13] = 9;
    CHECK(adx_parse(w.data(), w.size(), &h) == ADX_ERR_ENCRYPTED);
    w = v;
    w[4] = 2;
    CHECK(adx_parse(w.data(), w.size(), &h) == ADX_ERR_ENCODING);
    w = v;
    w[7] = 0;
    CHECK(adx_parse(w.data(), w.size(), &h) == ADX_ERR_LAYOUT);
    CHECK(std::strlen(adx_error_text(ADX_ERR_ENCRYPTED)) > 10);
    // truncated data: fewer samples decoded, never past the buffer
    CHECK(adx_parse(v.data(), v.size(), &h) == ADX_OK);
    std::vector<int16_t> out(h.total_samples);
    uint32_t got = adx_decode(&h, v.data(), v.size() / 2, out.data());
    CHECK(got > 0 && got < h.total_samples && got % 32 == 0);
    // random mutations: parse / decode must stay in bounds (sanitizers)
    std::mt19937 rng(1);
    for (int i = 0; i < 3000; ++i) {
        w = v;
        int nm = 1 + static_cast<int>(rng() % 8);
        for (int k = 0; k < nm; ++k) w[rng() % std::min<size_t>(w.size(), i & 1 ? w.size() : 0x40)] = static_cast<uint8_t>(rng());
        size_t n = rng() % 4 == 0 ? rng() % w.size() : w.size();
        if (adx_parse(w.data(), n, &h) == ADX_OK && static_cast<uint64_t>(h.total_samples) * h.channels < (1u << 24)) {
            std::vector<int16_t> o(static_cast<size_t>(h.total_samples) * h.channels + 1);
            adx_decode(&h, w.data(), n, o.data());
        }
    }
}

static void test_wav() {
    MediaPcm a{};
    auto pcm = music(5000, 2, 44100, 5);
    a.rate = 44100;
    a.channels = 2;
    a.frames = 5000;
    a.pcm = pcm.data();
    a.loop = 1;
    a.loop_start = 100;
    a.loop_end = 4000;
    size_t size = 0;
    uint8_t* w = wav_write(&a, &size);
    CHECK(w != nullptr && size == 44 + 20000 + 68);
    MediaPcm b{};
    char err[128];
    CHECK(wav_read(w, size, &b, err, sizeof err) == 0);
    CHECK(b.rate == 44100 && b.channels == 2 && b.frames == 5000 && b.source_bits == 16);
    CHECK(b.loop && b.loop_start == 100 && b.loop_end == 4000);
    CHECK(std::memcmp(b.pcm, pcm.data(), pcm.size() * 2) == 0);
    media_pcm_free(&b);
    // truncations never crash
    for (size_t n = 0; n < size; n += 7) {
        if (wav_read(w, n, &b, err, sizeof err) == 0) media_pcm_free(&b);
    }
    std::free(w);
    // 24-bit and float sources
    std::vector<uint8_t> f(44 + 6 * 4);
    std::memcpy(f.data(), "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\x44\xac\0\0\0\0\0\0\x03\0\x18\0data\x0c\0\0\0", 44);
    const int32_t v24[4] = {0x7FFFFF, -0x800000, 0x000080, -0x000081};
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 3; ++k) f[44 + static_cast<size_t>(i) * 3 + static_cast<size_t>(k)] = static_cast<uint8_t>(v24[i] >> (8 * k));
    f.resize(44 + 12);
    CHECK(wav_read(f.data(), f.size(), &b, err, sizeof err) == 0);
    CHECK(b.frames == 4 && b.source_bits == 24 && b.pcm[0] == 32767 && b.pcm[1] == -32768 && b.pcm[2] == 1 && b.pcm[3] == -1);
    media_pcm_free(&b);
    std::vector<uint8_t> g(44 + 8);
    std::memcpy(g.data(), "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x03\0\x01\0\x44\xac\0\0\0\0\0\0\x04\0\x20\0data\x08\0\0\0", 44);
    const float fv[2] = {0.5f, -1.5f};
    std::memcpy(g.data() + 44, fv, 8);
    CHECK(wav_read(g.data(), g.size(), &b, err, sizeof err) == 0);
    CHECK(b.source_float && b.frames == 2 && b.pcm[0] == 16384 && b.pcm[1] == -32768);
    media_pcm_free(&b);
}

static void flac_case(const std::vector<int16_t>& pcm, uint32_t ch, uint32_t rate, bool loop, const char* name) {
    MediaPcm a{};
    a.rate = rate;
    a.channels = ch;
    a.frames = static_cast<uint32_t>(pcm.size() / ch);
    a.pcm = const_cast<int16_t*>(pcm.data());
    a.loop = loop;
    a.loop_start = loop ? 7 : 0;
    a.loop_end = loop ? a.frames - 3 : 0;
    uint8_t* enc = nullptr;
    size_t size = 0;
    CHECK(flac_encode(&a, &enc, &size) == 0);
    MediaPcm b{};
    char err[128] = {0};
    int md5 = 0;
    int r = flac_decode(enc, size, &b, &md5, err, sizeof err);
    CHECK(r == 0);
    if (r) std::printf("  flac %s: %s\n", name, err);
    CHECK(md5 == 1);
    CHECK(b.frames == a.frames && b.channels == ch && b.rate == rate);
    CHECK(b.frames == a.frames && std::memcmp(b.pcm, pcm.data(), pcm.size() * 2) == 0);
    CHECK(b.loop == (loop ? 1 : 0) && b.loop_start == a.loop_start && b.loop_end == a.loop_end);
    std::printf("  FLAC %s: %zu -> %zu bytes (%.0f %%)\n", name, pcm.size() * 2, size, 100.0 * static_cast<double>(size) / static_cast<double>(pcm.size() * 2));
    media_pcm_free(&b);
    // damaged files: an error or a shorter sound, never a crash
    std::mt19937 rng(static_cast<unsigned>(size));
    for (int i = 0; i < 200; ++i) {
        std::vector<uint8_t> w(enc, enc + size);
        w[rng() % w.size()] ^= static_cast<uint8_t>(1u << (rng() % 8));
        size_t n = i % 3 == 0 ? rng() % w.size() : w.size();
        if (flac_decode(w.data(), n, &b, nullptr, err, sizeof err) == 0) media_pcm_free(&b);
    }
    std::free(enc);
}

static void test_flac() {
    flac_case(music(48000 * 2, 2, 48000, 1), 2, 48000, true, "stéréo 48 kHz, boucle");
    flac_case(music(30001, 1, 24000, 2), 1, 24000, false, "mono 24 kHz");
    flac_case(music(10, 1, 22050, 3), 1, 22050, false, "10 échantillons");
    flac_case(std::vector<int16_t>(9000, 0), 1, 32000, false, "silence");
    flac_case(music(5000, 3, 12345, 4), 3, 12345, false, "3 voies, 12345 Hz");
    std::vector<int16_t> noise(20000);
    std::mt19937 rng(8);
    for (auto& s : noise) s = static_cast<int16_t>(rng());
    flac_case(noise, 2, 44100, false, "bruit blanc (verbatim)");
    std::vector<int16_t> ext(8000);
    for (size_t i = 0; i < ext.size(); ++i) ext[i] = static_cast<int16_t>(i % 2 ? 32767 : -32768);
    flac_case(ext, 2, 44100, false, "extrêmes");
}

// ---------- real discs ----------
static void check_adx_blob(const std::vector<uint8_t>& b, const std::string& where, int& files, int& errors, int& refused, int& reenc) {
    AdxHeader h;
    int r = adx_parse(b.data(), b.size(), &h);
    if (r != ADX_OK) {
        ++refused;
        std::printf("  refusé %s : %s\n", where.c_str(), adx_error_text(r));
        return;
    }
    ++files;
    std::vector<int16_t> out(static_cast<size_t>(h.total_samples) * h.channels);
    uint32_t got = adx_decode(&h, b.data(), b.size(), out.data());
    if (got != h.total_samples) {
        ++errors;
        std::printf("  %s : %u échantillons décodés sur %u\n", where.c_str(), got, h.total_samples);
    }
    // looped music: re-encode with the header kept, compare the header
    if (h.loop && reenc < 6) {
        ++reenc;
        AdxEncodeParams p{};
        p.rate = h.rate;
        p.channels = h.channels;
        p.keep = &h;
        p.pad_to = b.size();
        uint8_t* enc = nullptr;
        size_t size = 0;
        CHECK(adx_encode(out.data(), h.total_samples, &p, &enc, &size) == ADX_OK);
        CHECK(size == b.size());
        size_t histo = h.version == 4 ? 0x18 : 0;
        bool same = std::memcmp(enc, b.data(), histo ? histo : h.data_offset) == 0 &&
                    (!histo || std::memcmp(enc + 0x20, b.data() + 0x20, h.data_offset - 0x20) == 0);
        CHECK(same);
        AdxHeader h2;
        CHECK(adx_parse(enc, size, &h2) == ADX_OK);
        std::vector<int16_t> out2(out.size());
        CHECK(adx_decode(&h2, enc, size, out2.data()) == h.total_samples);
        double s = snr(out.data(), out2.data(), out.size());
        std::printf("  %s : boucle %u..%u, réencodé, en-tête %s, SNR %.1f dB\n", where.c_str(), h.loop_start, h.loop_end,
                    same ? "identique" : "DIFFÉRENT", s);
        CHECK(s > 15.0);
        std::free(enc);
    }
}

static uint32_t be32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void test_disc(const std::string& path) {
    try {
        ps2::ReadOnlyFile file{std::filesystem::path(path)};
        int files = 0, errors = 0, refused = 0, reenc = 0;
        uint8_t magic[0x30];
        file.read_at(0, magic);
        if (be32(magic + 0x1C) == 0xC2339F3D) { // GameCube disc
            uint8_t fh[8];
            file.read_at(0x424, fh);
            uint32_t fst = be32(fh), fsz = be32(fh + 4);
            CHECK(fsz < (64u << 20));
            auto t = file.read_vec(fst, fsz);
            uint32_t count = be32(t.data() + 8);
            CHECK(static_cast<uint64_t>(count) * 12 <= fsz);
            const char* names = reinterpret_cast<const char*>(t.data()) + static_cast<size_t>(count) * 12;
            size_t names_len = fsz - static_cast<size_t>(count) * 12;
            for (uint32_t i = 1; i < count; ++i) {
                const uint8_t* e = t.data() + static_cast<size_t>(i) * 12;
                if (e[0] & 1) continue;
                uint32_t no = be32(e) & 0xFFFFFF;
                if (no >= names_len) continue;
                std::string n(names + no, strnlen(names + no, names_len - no));
                if (n.size() < 4 || strcasecmp(n.c_str() + n.size() - 4, ".adx") != 0) continue;
                auto b = file.read_vec(be32(e + 4), be32(e + 8));
                check_adx_blob(b, n, files, errors, refused, reenc);
            }
        } else {
            ps2::IsoImage iso(file);
            for (const auto& e : iso.entries()) {
                if (e.is_directory || e.path.size() < 4 || strcasecmp(e.path.c_str() + e.path.size() - 4, ".AFS") != 0) continue;
                ps2::IsoFileSource src = iso.open(e);
                if (!ps2::is_afs(src)) continue;
                ps2::AfsArchive a = ps2::parse_afs(src);
                for (size_t k = 0; k < a.entries.size(); ++k) {
                    const auto& x = a.entries[k];
                    if (x.size < 0x20) continue;
                    auto head = src.read_vec(x.offset, 2);
                    if (head[0] != 0x80 || head[1] != 0) continue;
                    auto b = src.read_vec(x.offset, x.size);
                    check_adx_blob(b, e.path + "#" + std::to_string(k), files, errors, refused, reenc);
                }
            }
        }
        std::printf("  %s : %d ADX décodés, %d avec un nombre d'échantillons différent de l'en-tête, %d refusés\n", path.c_str(), files,
                    errors, refused);
        CHECK(files > 0 && errors == 0);
    } catch (const std::exception& ex) {
        std::printf("  %s : %s\n", path.c_str(), ex.what());
        CHECK(false);
    }
}

int main() {
    test_md5();
    test_adx_roundtrip(1, 24000, 3, 24000);
    test_adx_roundtrip(2, 48000, 4, 48000 + 17);
    test_adx_roundtrip(3, 32000, 4, 3000);
    test_adx_loop();
    test_adx_errors();
    test_wav();
    test_flac();
    if (const char* isos = std::getenv("DBZ_MEDIA_TEST_ISOS")) {
        std::string s = isos;
        size_t pos = 0;
        while (pos <= s.size()) {
            size_t end = s.find(';', pos);
            if (end == std::string::npos) end = s.size();
            if (end > pos) test_disc(s.substr(pos, end - pos));
            pos = end + 1;
        }
    } else {
        std::printf("DBZ_MEDIA_TEST_ISOS absent : tests sur disques réels ignorés\n");
    }
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
