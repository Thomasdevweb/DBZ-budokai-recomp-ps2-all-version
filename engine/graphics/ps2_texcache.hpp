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
#include <list>
#include <thread>
#include <unordered_map>
#include <unordered_set>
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

// DEC-132: the pack's textures in the order a game first drew them (usage
// list, one file per game written by the runner in the player's data dir):
// the next sessions decode them first, so a small memory budget holds what
// the game asks for. bytes: decoded size (0: not known).
// FR : liste d'usage : textures dans l'ordre ou le jeu les a dessinees.
struct TexUsage {
    uint64_t name = 0;
    uint64_t bytes = 0;
};
// The list in path; false (out empty) if missing, larger than max_entries
// lines, or not exactly in the format texusage_write makes (untrusted file:
// bounded read, every line checked).
bool texusage_read(const char* path, size_t max_entries, std::vector<TexUsage>* out);
// Written as path + ".tmp", then put in place in one step; false on failure.
bool texusage_write(const char* path, const std::vector<TexUsage>& list);
// old, then the names of now that old does not have, in their order (a name
// of both keeps its place in old and the size known last); at most
// max_entries.
std::vector<TexUsage> texusage_merge(const std::vector<TexUsage>& old, const std::vector<TexUsage>& now, size_t max_entries);
// Budget for a list of list_bytes: room for it and half more (textures new
// in this session), at least 1 GiB, at most auto_budget().
size_t texusage_budget(uint64_t list_bytes);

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
        uint64_t extra_started = 0; // DEC-132: extra workers started while the game waited
        uint64_t extra_decoded = 0; // textures they decoded
        uint64_t demand_peak = 0;   // DEC-133: most textures asked for and not ready at once (queued + being decoded)
        int extra_live = 0;         // extra workers running now
        int running = 0;            // textures being decoded now
    };

    // budget: bytes of decoded textures kept (0: auto, a quarter of the
    // RAM); workers: decoding threads (0: auto); preload: decode the whole
    // pack in the background, the names of `first` (a usage list) first, in
    // their order (names not in the pack skipped); extra: workers added
    // while the game waits for a texture and every worker is busy (-1: auto,
    // auto_extra()), niced like the others, gone after 1 s without demand
    TexCache(Ps2TexPack* pack, size_t budget, int workers, bool preload, const std::vector<uint64_t>* first = nullptr, int extra = -1);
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
    // DEC-133, tests only: while on, a decode taken by a worker waits
    // before decoding (counted as running), so a burst of requests is
    // queued whatever the machine's load (wait() must not be called then)
    void hold_decoding(bool on);
    Stats stats();
    // DEC-132: the names asked for (get()), in the order of their first
    // request, with their decoded size when known; unreadable ones left out
    std::vector<TexUsage> usage();
    static size_t auto_budget();
    static int auto_workers();
    static int auto_extra(int workers); // host threads - 4 at most 8, minus workers

private:
    struct Slot {
        std::shared_ptr<const Tex> tex;
        uint64_t used = 0; // stamp of the last get()
        bool busy = false; // being decoded
        bool queued = false; // in demand_
        bool wanted = false; // get() while busy: kept as a demand when done
        bool bad = false;
        bool preloaded_unused = false;
        bool asked = false;  // DEC-132: in asked_
        uint64_t bytes = 0;  // decoded size, once known
    };
    struct Extra {
        std::thread t;
        bool done = false;
    };
    void run();
    void run_extra(Extra* me);
    bool next_demand(uint64_t* name);
    bool next_job(uint64_t* name, bool* demand);
    void decode(uint64_t name, bool demand, bool extra, std::unique_lock<std::mutex>& lk);
    void finish(uint64_t name, bool demand, Tex* t);
    void evict_for(size_t bytes, uint64_t keep);

    Ps2TexPack* pack_;
    size_t budget_;
    std::mutex m_;
    std::condition_variable cv_, idle_cv_, hold_cv_;
    std::deque<uint64_t> demand_;
    std::vector<uint64_t> order_;       // DEC-132: preload order (usage list, then the pack's order)
    std::unordered_set<uint64_t> listed_; // names of the usage list: kept before other preloaded ones
    std::vector<uint64_t> asked_;       // DEC-132: first requests, in order
    std::list<Extra> extras_;
    int extra_max_ = 0, extra_live_ = 0;
    uint32_t preload_next_ = 0, preload_n_ = 0;
    std::unordered_map<uint64_t, Slot> slots_;
    uint64_t stamp_ = 1; // 1: preloaded listed textures not drawn yet (0: other preloaded ones)
    int running_ = 0; // jobs being decoded
    bool stop_ = false;
    bool hold_ = false; // (tests: hold_decoding)
    Stats st_;
    std::atomic<uint64_t> gen_{0};
    std::vector<std::thread> threads_;
};

} // namespace ps2gpu

#endif
