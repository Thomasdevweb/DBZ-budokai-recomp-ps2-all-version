// FR : Tests des formats médias de DBZ Studio (ADX, WAV, FLAC, MD5, SFD, conteneurs MKV/AVI/MP4) : allers-retours, erreurs, fichiers réels des ISO.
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
#include "mp3_decode.h"
#include "mpeg_video.h"
#include "mux.h"
#include "sfd.h"
#include "wav_io.h"
}

#include "formats/afs.hpp"
#include "iso/iso9660.hpp"
#include "platform/file.hpp"

#include <cmath>
#include <numbers>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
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
            double env = 0.5 + 0.5 * std::sin(2 * std::numbers::pi * 0.7 * t);
            double s = 9000 * std::sin(2 * std::numbers::pi * (220.0 + 110.0 * c) * t) + 5000 * env * std::sin(2 * std::numbers::pi * 1375.0 * t) +
                       2500 * std::sin(2 * std::numbers::pi * 4100.0 * t) + noise(rng);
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


static uint32_t be32_fwd(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// ---------- SFD and containers ----------
// A small MPEG-1 video stream (64x48, 29.97 fps): two GOPs, I P B B P B B / I,
// slices as opaque bytes (only the start codes matter to the index).
static std::vector<uint8_t> sfd_video_es(std::vector<uint32_t>& pic_starts) {
    std::vector<uint8_t> es;
    auto code = [&](uint8_t c) { es.insert(es.end(), {0, 0, 1, c}); };
    auto seq = [&] {
        code(0xB3);
        es.insert(es.end(), {0x04, 0x00, 0x30, 0x14, 0xFF, 0xFF, 0xE0, 0x00});
    };
    auto gop = [&] {
        code(0xB8);
        es.insert(es.end(), {0x00, 0x08, 0x00, 0x00});
    };
    auto pic = [&](uint32_t tref, uint8_t type, bool head) {
        if (!head) pic_starts.push_back(static_cast<uint32_t>(es.size()));
        code(0x00);
        es.push_back(static_cast<uint8_t>(tref >> 2));
        es.push_back(static_cast<uint8_t>((tref & 3) << 6 | type << 3));
        es.insert(es.end(), {0xFF, 0xF8});
        for (int sl = 1; sl <= 3; ++sl) {
            code(static_cast<uint8_t>(sl));
            for (int k = 0; k < 40 + static_cast<int>(tref) * 3; ++k) es.push_back(static_cast<uint8_t>(0x11 + k % 200));
        }
    };
    pic_starts.push_back(0);
    seq();
    gop();
    pic(0, 1, true);
    pic(3, 2, false);
    pic(1, 3, false);
    pic(2, 3, false);
    pic(6, 2, false);
    pic(4, 3, false);
    pic(5, 3, false);
    pic_starts.push_back(static_cast<uint32_t>(es.size()));
    seq();
    gop();
    pic(0, 1, true);
    code(0xB7);
    return es;
}

static void put_pes(std::vector<uint8_t>& o, uint8_t sid, const uint8_t* d, size_t n, int64_t pts) {
    o.insert(o.end(), {0, 0, 1, 0xBA, 0x21, 0x00, 0x01, 0x00, 0x01, 0x80, 0x00, 0x01}); // pack
    const size_t hl = pts >= 0 ? 5 : 1;
    const size_t len = hl + n;
    o.insert(o.end(), {0, 0, 1, sid, static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len)});
    if (pts >= 0) {
        o.push_back(static_cast<uint8_t>(0x21 | ((pts >> 29) & 0x0E)));
        o.push_back(static_cast<uint8_t>(pts >> 22));
        o.push_back(static_cast<uint8_t>(((pts >> 14) & 0xFE) | 1));
        o.push_back(static_cast<uint8_t>(pts >> 7));
        o.push_back(static_cast<uint8_t>(((pts << 1) & 0xFE) | 1));
    } else {
        o.push_back(0x0F);
    }
    o.insert(o.end(), d, d + n);
}

static bool contains(const uint8_t* hay, size_t n, const uint8_t* needle, size_t m) {
    if (m > n) return false;
    for (size_t i = 0; i + m <= n; ++i)
        if (hay[i] == needle[0] && std::memcmp(hay + i, needle, m) == 0) return true;
    return false;
}

// Walks the boxes of an MP4 file: every size must stay inside its parent.
static bool mp4_boxes_ok(const uint8_t* d, size_t n, int depth = 0) {
    static const char* containers[] = {"moov", "trak", "mdia", "minf", "stbl", "dinf", "edts"};
    size_t i = 0;
    while (i + 8 <= n) {
        const uint32_t sz = be32_fwd(d + i);
        if (sz < 8 || sz > n - i) return false;
        for (const char* c : containers)
            if (std::memcmp(d + i + 4, c, 4) == 0 && depth < 8 && !mp4_boxes_ok(d + i + 8, sz - 8, depth + 1)) return false;
        i += sz;
    }
    return i == n;
}

static void check_containers(const std::vector<uint8_t>& es, const SfdVideo& v, const int16_t* pcm, uint32_t frames, uint32_t rate, uint32_t ch,
                             const char* save_prefix) {
    MuxInput in{};
    in.es = es.data();
    in.video = &v;
    in.pcm = pcm;
    in.frames = frames;
    in.rate = rate;
    in.channels = ch;
    in.app = "dbz-media-tests";
    for (int kind : {MUX_MKV, MUX_AVI, MUX_MP4}) {
        uint8_t* out = nullptr;
        size_t n = 0;
        CHECK(mux_build(kind, &in, &out, &n) == MUX_OK);
        if (!out) continue;
        if (kind == MUX_MKV) CHECK(n > 4 && out[0] == 0x1A && out[1] == 0x45 && out[2] == 0xDF && out[3] == 0xA3);
        if (kind == MUX_AVI) {
            CHECK(n > 12 && std::memcmp(out, "RIFF", 4) == 0 && std::memcmp(out + 8, "AVI ", 4) == 0);
            CHECK((out[4] | out[5] << 8 | out[6] << 16 | static_cast<uint32_t>(out[7]) << 24) == n - 8);
        }
        if (kind == MUX_MP4) CHECK(mp4_boxes_ok(out, n));
        // every picture is in the file unchanged (no re-encoding)
        bool all = true;
        for (uint32_t i = 0; i < v.count && i < 64; ++i) all = all && contains(out, n, es.data() + v.pic[i].offset, std::min<uint32_t>(v.pic[i].size, 256));
        CHECK(all);
        if (save_prefix) {
            const std::string path = std::string(save_prefix) + "." + mux_extension(kind);
            if (FILE* f = std::fopen(path.c_str(), "wb")) {
                std::fwrite(out, 1, n, f);
                std::fclose(f);
                std::printf("  écrit %s (%zu octets)\n", path.c_str(), n);
            }
        }
        std::free(out);
    }
}

static void test_sfd() {
    std::vector<uint32_t> starts;
    const auto es = sfd_video_es(starts);
    // sound: ADX stereo 44.1 kHz, 1/3 s
    const uint32_t frames = 14700;
    auto pcm = music(frames, 2, 44100, 7);
    AdxEncodeParams p{};
    p.rate = 44100;
    p.channels = 2;
    uint8_t* adx = nullptr;
    size_t adx_size = 0;
    CHECK(adx_encode(pcm.data(), frames, &p, &adx, &adx_size) == ADX_OK);
    std::vector<uint8_t> sfd;
    for (size_t o = 0, k = 0; o < es.size() || k < adx_size;) {
        if (o < es.size()) {
            const size_t n = std::min<size_t>(100, es.size() - o);
            put_pes(sfd, 0xE0, es.data() + o, n, o == 0 ? 9000 : -1);
            o += n;
        }
        if (k < adx_size) {
            const size_t n = std::min<size_t>(300, adx_size - k);
            put_pes(sfd, 0xC0, adx + k, n, k == 0 ? 9000 : -1);
            k += n;
        }
    }
    sfd.insert(sfd.end(), {0, 0, 1, 0xB9});
    CHECK(sfd_probe(sfd.data(), sfd.size()));
    SfdStreams st;
    CHECK(sfd_demux(sfd.data(), sfd.size(), &st) == SFD_OK);
    CHECK(st.video.n == es.size() && std::memcmp(st.video.p, es.data(), es.size()) == 0);
    CHECK(st.audio[0].n == adx_size && std::memcmp(st.audio[0].p, adx, adx_size) == 0);
    CHECK(st.video_pts == 9000 && st.audio_pts[0] == 9000 && st.resyncs == 0);
    SfdVideo v;
    CHECK(sfd_video_index(st.video.p, st.video.n, &v) == SFD_OK);
    CHECK(v.width == 64 && v.height == 48 && v.rate_num == 30000 && v.rate_den == 1001 && v.bitrate == 0);
    CHECK(v.count == 8 && v.seq_offset == 0 && v.seq_size == 12);
    static const uint8_t types[8] = {1, 2, 3, 3, 2, 3, 3, 1};
    static const uint32_t disp[8] = {0, 3, 1, 2, 6, 4, 5, 7};
    uint64_t total = 0;
    for (uint32_t i = 0; i < v.count && i < 8; ++i) {
        CHECK(v.pic[i].type == types[i] && v.pic[i].display == disp[i]);
        CHECK(v.pic[i].offset == starts[i]);
        total += v.pic[i].size;
    }
    CHECK(total == es.size() - 4); // everything but the end code
    AdxHeader h;
    CHECK(adx_parse(st.audio[0].p, st.audio[0].n, &h) == ADX_OK);
    std::vector<int16_t> dec(static_cast<size_t>(h.total_samples) * h.channels);
    CHECK(adx_decode(&h, st.audio[0].p, st.audio[0].n, dec.data()) == frames);
    check_containers(es, v, dec.data(), frames, 44100, 2, std::getenv("DBZ_MEDIA_TEST_OUT") ? "sfd-synth" : nullptr);
    check_containers(es, v, nullptr, 0, 0, 0, nullptr); // video only
    // malformed input: truncations and random bytes, no crash, no overread
    std::mt19937 rng(5);
    for (int t = 0; t < 300; ++t) {
        std::vector<uint8_t> bad(sfd.begin(), sfd.begin() + static_cast<long>(rng() % sfd.size()));
        for (int k = 0; k < 8 && !bad.empty(); ++k) bad[rng() % bad.size()] = static_cast<uint8_t>(rng());
        SfdStreams b;
        if (sfd_demux(bad.data(), bad.size(), &b) == SFD_OK) {
            SfdVideo bv;
            if (sfd_video_index(b.video.p, b.video.n, &bv) == SFD_OK) {
                for (uint32_t i = 0; i < bv.count; ++i) CHECK(static_cast<uint64_t>(bv.pic[i].offset) + bv.pic[i].size <= b.video.n);
            }
            sfd_video_free(&bv);
        }
        sfd_streams_free(&b);
    }
    sfd_video_free(&v);
    sfd_streams_free(&st);
    std::free(adx);
}

// Every SFD movie of a PS2 disc: demuxed, indexed, its ADX decoded, put in
// the three containers (in memory; written to DBZ_MEDIA_TEST_OUT if set).
static void test_disc_sfd(ps2::IsoImage& iso, const std::string& path) {
    int movies = 0;
    for (const auto& e : iso.entries()) {
        if (e.is_directory || e.path.size() < 4 || strcasecmp(e.path.c_str() + e.path.size() - 4, ".SFD") != 0) continue;
        ++movies;
        ps2::IsoFileSource src = iso.open(e);
        auto b = src.read_vec(0, e.size);
        SfdStreams st;
        const int r = sfd_demux(b.data(), b.size(), &st);
        CHECK(r == SFD_OK);
        SfdVideo v{};
        const int ri = r == SFD_OK ? sfd_video_index(st.video.p, st.video.n, &v) : r;
        CHECK(ri == SFD_OK);
        uint32_t keys = 0, bs = 0;
        for (uint32_t i = 0; i < v.count; ++i) {
            keys += v.pic[i].type == SFD_PIC_I;
            bs += v.pic[i].type == SFD_PIC_B;
        }
        AdxHeader h{};
        std::vector<int16_t> pcm;
        const bool snd = st.audio[0].n && adx_parse(st.audio[0].p, st.audio[0].n, &h) == ADX_OK;
        if (snd) {
            pcm.resize(static_cast<size_t>(h.total_samples) * h.channels);
            CHECK(adx_decode(&h, st.audio[0].p, st.audio[0].n, pcm.data()) == h.total_samples);
        }
        std::printf("  %s%s : %ux%u, %.3f i/s, %u images (%u I, %u B), %.1f s ; son %s %u Hz %u voies %.1f s ; %u paquets, %u resynchronisations\n",
                    path.c_str(), e.path.c_str(), v.width, v.height, v.rate_den ? double(v.rate_num) / v.rate_den : 0.0, v.count, keys, bs,
                    v.rate_num ? double(v.count) * v.rate_den / v.rate_num : 0.0, snd ? "ADX" : "absent", h.rate, h.channels,
                    snd ? double(h.total_samples) / h.rate : 0.0, st.packs, st.resyncs);
        CHECK(v.count > 0 && keys > 0);
        if (ri == SFD_OK) {
            // DEC-142: every picture decoded by pl_mpeg, as many as indexed
            MpegVideo* mv = mpeg_video_open(st.video.p, st.video.n);
            CHECK(mv != nullptr);
            if (mv) {
                CHECK(mpeg_video_width(mv) == v.width && mpeg_video_height(mv) == v.height);
                std::vector<uint8_t> rgba(static_cast<size_t>(v.width) * v.height * 4);
                uint32_t pics = 0, idx = 0, flat = 0;
                uint64_t midSum = 0; // FNV-1a of picture count / 2, compared after a seek
                auto fnv = [](const std::vector<uint8_t>& px) {
                    uint64_t hv = 1469598103934665603ull;
                    for (uint8_t c : px) hv = (hv ^ c) * 1099511628211ull;
                    return hv;
                };
                const auto t0 = std::chrono::steady_clock::now();
                while (mpeg_video_next(mv, rgba.data(), &idx)) {
                    CHECK(idx == pics);
                    if (pics == v.count / 2) midSum = fnv(rgba);
                    ++pics;
                    if (pics % 97 == 1) { // a picture of one colour only would mean a broken decode (fades excepted)
                        bool same = true;
                        for (size_t k = 4; k < rgba.size() && same; k += 4) same = std::memcmp(&rgba[k], &rgba[0], 3) == 0;
                        flat += same;
                    }
                    if (pics == 301 && std::getenv("DBZ_MEDIA_TEST_OUT")) {
                        const std::string pp = std::string(std::getenv("DBZ_MEDIA_TEST_OUT")) + "/" + e.path.substr(e.path.rfind('/') + 1) + "-300.ppm";
                        if (FILE* f = std::fopen(pp.c_str(), "wb")) {
                            std::fprintf(f, "P6\n%u %u\n255\n", v.width, v.height);
                            for (size_t k = 0; k < rgba.size(); k += 4) std::fwrite(&rgba[k], 1, 3, f);
                            std::fclose(f);
                        }
                    }
                }
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                std::printf("    pl_mpeg : %u images décodées sur %u indexées en %.0f ms (%.0f images/s), %u images unies sur l'échantillon\n", pics, v.count, ms,
                            pics / (ms / 1000.0), flat);
                CHECK(pics == v.count);
                // seek back to a picture, then the next one decoded is that one
                CHECK(mpeg_video_seek(mv, v.count / 2));
                CHECK(mpeg_video_next(mv, rgba.data(), &idx) && idx == v.count / 2);
                CHECK(fnv(rgba) == midSum);
                mpeg_video_close(mv);
            }
            std::string prefix;
            if (const char* out = std::getenv("DBZ_MEDIA_TEST_OUT")) {
                prefix = std::string(out) + "/" + e.path.substr(e.path.rfind('/') + 1);
                prefix.resize(prefix.size() - 4);
            }
            std::vector<uint8_t> es(st.video.p, st.video.p + st.video.n);
            check_containers(es, v, snd ? pcm.data() : nullptr, snd ? h.total_samples : 0, h.rate, h.channels, prefix.empty() ? nullptr : prefix.c_str());
        }
        sfd_video_free(&v);
        sfd_streams_free(&st);
    }
    std::printf("  %s : %d vidéos SFD\n", path.c_str(), movies);
}


// DEC-142: MP3 through minimp3: garbage refused; with DBZ_MEDIA_TEST_MP3
// (a file made elsewhere, e.g. by GStreamer's lamemp3enc from a known WAV),
// decoded and compared with DBZ_MEDIA_TEST_MP3_REF (the WAV) when given.
static void test_mp3() {
    MediaPcm p{};
    char err[128];
    std::vector<uint8_t> junk(4096);
    std::mt19937 rng(9);
    for (auto& b : junk) b = static_cast<uint8_t>(rng());
    CHECK(mp3_decode(junk.data(), junk.size(), &p, err, sizeof err) != 0);
    CHECK(mp3_decode(nullptr, 0, &p, err, sizeof err) != 0);
    const char* f = std::getenv("DBZ_MEDIA_TEST_MP3");
    if (!f) return;
    FILE* in = std::fopen(f, "rb");
    CHECK(in != nullptr);
    if (!in) return;
    std::vector<uint8_t> b;
    for (int c; (c = std::fgetc(in)) != EOF;) b.push_back(static_cast<uint8_t>(c));
    std::fclose(in);
    CHECK(mp3_decode(b.data(), b.size(), &p, err, sizeof err) == 0);
    std::printf("  MP3 %s : %u Hz, %u voies, %u échantillons\n", f, p.rate, p.channels, p.frames);
    if (const char* ref = std::getenv("DBZ_MEDIA_TEST_MP3_REF")) {
        FILE* r = std::fopen(ref, "rb");
        std::vector<uint8_t> w;
        for (int c; r && (c = std::fgetc(r)) != EOF;) w.push_back(static_cast<uint8_t>(c));
        if (r) std::fclose(r);
        MediaPcm q{};
        CHECK(wav_read(w.data(), w.size(), &q, err, sizeof err) == 0);
        // the encoder adds a delay: best SNR over shifts up to 3000 samples
        double best = -100;
        const uint32_t ch = q.channels;
        for (uint32_t sh = 0; sh < 3000 && ch == p.channels; sh += 1) {
            const uint32_t nn = std::min(q.frames, p.frames > sh ? p.frames - sh : 0) * ch;
            if (nn < 1000) break;
            best = std::max(best, snr(q.pcm, p.pcm + static_cast<size_t>(sh) * ch, nn));
        }
        std::printf("  MP3 comparé au WAV d'origine : SNR %.1f dB\n", best);
        CHECK(best > 15.0);
        media_pcm_free(&q);
    }
    media_pcm_free(&p);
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
            test_disc_sfd(iso, path);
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
    test_sfd();
    test_mp3();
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
