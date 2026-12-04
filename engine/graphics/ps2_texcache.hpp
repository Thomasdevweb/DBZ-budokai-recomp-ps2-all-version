// FR : Cache des textures d'un pack : décodage des PNG sur des fils à part, préchargement en mémoire (ISSUE-120).
//
// Texture cache of a pack (ISSUE-120). Decoding a PNG of an HD pack takes
// 10 to 120 ms: done while drawing, it held the picture back (hitches in
// cutscenes and fights). Here worker threads, at a lower priority than the
// game's own threads, decode the pack's PNG files into memory:
//  - preload: every texture of the pack, in the background from the start,
//    as long as the memory budget allows;
//  - on demand: a texture the game draws that is not ready yet goes first in
//    line; the original is drawn until it is ready (a few pictures).
// The renderer only copies a ready texture (no decoding on its thread).
// When the budget is full, the textures used least recently make room for
// the ones the game asks for. Nothing here runs game code; the pack's files
// are untrusted data read by ps2_texpack (bounded PNG/zip readers).
#ifndef PS2_TEXCACHE_HPP
#define PS2_TEXCACHE_HPP

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "graphics/ps2_texpack.h"

namespace ps2gpu {

// Texels of a w x h picture and of its `levels` smaller ones (each half
// the size, at least 1).
size_t mip_texels(uint32_t w, uint32_t h, uint32_t levels);
// The smaller levels of an RGBA picture (malloc'd px, GS alpha scale)
// appended after it, down to 1 x 1: px reallocated (NULL: no memory, px
// freed). Each texel is the average of the 2 x 2 above it, colours weighted
// by alpha (no dark fringe around transparent parts).
uint8_t* mip_chain(uint8_t* px, uint32_t w, uint32_t h, uint32_t* levels);

class TexCache {
public:
    struct Tex {
        uint32_t w = 0, h = 0;
        uint32_t levels = 0;   // smaller levels after the picture (mip_chain)
        uint8_t* px = nullptr; // RGBA, GS alpha scale (ps2_texpack_load), then the levels
        ~Tex();
    };
    enum State { READY, PENDING, NONE };
    struct Stats {
        uint64_t preloaded = 0;   // decoded by the preload
        uint64_t on_demand = 0;   // decoded because the game drew them first
        uint64_t waits = 0;       // get() that found the texture not ready
        uint64_t evicted = 0;     // dropped to stay within the budget
        uint64_t failed = 0;      // unreadable entries
        uint64_t bytes = 0;       // decoded bytes held now
        uint64_t preload_total = 0, preload_left = 0;
        bool preload_full = false; // preload stopped: budget reached
    };

    // budget: bytes of decoded textures kept (0: auto, a quarter of the
    // RAM); workers: decoding threads (0: auto); preload: decode the whole
    // pack in the background
    TexCache(Ps2TexPack* pack, size_t budget, int workers, bool preload);
    ~TexCache();
    TexCache(const TexCache&) = delete;
    TexCache& operator=(const TexCache&) = delete;

    // texture `name` of the pack: READY (*out set), PENDING (asked first in
    // line, try again when ready_gen() changes) or NONE (unreadable)
    State get(uint64_t name, std::shared_ptr<const Tex>* out);
    // grows each time a texture becomes ready (or fails)
    uint64_t ready_gen() const { return gen_.load(std::memory_order_acquire); }
    // blocks until the preload and every pending request are done
    void wait();
    Stats stats();
    static size_t auto_budget();
    static int auto_workers();

private:
    struct Slot {
        std::shared_ptr<const Tex> tex;
        uint64_t used = 0; // stamp of the last get()
        bool busy = false; // being decoded
        bool queued = false; // in demand_
        bool wanted = false; // get() while busy: kept as a demand when done
        bool bad = false;
        bool preloaded_unused = false;
    };
    void run();
    bool next_job(uint64_t* name, bool* demand);
    void finish(uint64_t name, bool demand, Tex* t);
    void evict_for(size_t bytes, uint64_t keep);

    Ps2TexPack* pack_;
    size_t budget_;
    std::mutex m_;
    std::condition_variable cv_, idle_cv_;
    std::deque<uint64_t> demand_;
    uint32_t preload_next_ = 0, preload_n_ = 0;
    std::unordered_map<uint64_t, Slot> slots_;
    uint64_t stamp_ = 0;
    int running_ = 0; // jobs being decoded
    bool stop_ = false;
    Stats st_;
    std::atomic<uint64_t> gen_{0};
    std::vector<std::thread> threads_;
};

} // namespace ps2gpu

#endif
