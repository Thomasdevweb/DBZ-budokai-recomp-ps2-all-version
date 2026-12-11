// FR : Cache des textures d'un pack : décodage sur des fils à part, préchargement (ISSUE-120).
// See ps2_texcache.hpp.
#include "graphics/ps2_texcache.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif

namespace ps2gpu {

TexCache::Tex::~Tex() { std::free(px); }

size_t mip_texels(uint32_t w, uint32_t h, uint32_t levels) {
    size_t n = 0;
    for (uint32_t l = 0; l <= levels; ++l) {
        n += size_t{w} * h;
        w = std::max(w >> 1, 1u);
        h = std::max(h >> 1, 1u);
    }
    return n;
}

uint8_t* mip_chain(uint8_t* px, uint32_t w, uint32_t h, uint32_t* levels) {
    uint32_t n = 0;
    for (uint32_t a = w, b = h; a > 1 || b > 1; a = std::max(a >> 1, 1u), b = std::max(b >> 1, 1u)) ++n;
    *levels = 0;
    if (!n || !px) return px;
    auto* out = static_cast<uint8_t*>(std::realloc(px, mip_texels(w, h, n) * 4u));
    if (!out) { std::free(px); return nullptr; }
    uint8_t* src = out;
    for (uint32_t l = 0; l < n; ++l) {
        uint32_t nw = std::max(w >> 1, 1u), nh = std::max(h >> 1, 1u);
        uint8_t* dst = src + size_t{w} * h * 4u;
        for (uint32_t y = 0; y < nh; ++y)
            for (uint32_t x = 0; x < nw; ++x) {
                uint32_t xs[2] = {x * 2u, std::min(x * 2u + 1u, w - 1u)}, ys[2] = {y * 2u, std::min(y * 2u + 1u, h - 1u)};
                uint32_t sum[4] = {}, plain[3] = {};
                for (uint32_t j = 0; j < 2; ++j)
                    for (uint32_t i = 0; i < 2; ++i) {
                        const uint8_t* q = src + (size_t{ys[j]} * w + xs[i]) * 4u;
                        for (int c = 0; c < 3; ++c) { sum[c] += uint32_t{q[c]} * q[3]; plain[c] += q[c]; }
                        sum[3] += q[3];
                    }
                uint8_t* o = dst + (size_t{y} * nw + x) * 4u;
                for (int c = 0; c < 3; ++c) o[c] = static_cast<uint8_t>(sum[3] ? (sum[c] + sum[3] / 2u) / sum[3] : (plain[c] + 2u) / 4u);
                o[3] = static_cast<uint8_t>((sum[3] + 2u) / 4u);
            }
        src = dst;
        w = nw;
        h = nh;
    }
    *levels = n;
    return out;
}

namespace {

// the workers give way to the game's threads (EE, VU1, GS, sound): decoding
// late only shows the original texture a little longer
// FR : priorité basse : le jeu passe avant le décodage
void lower_priority() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
    // on Linux the nice value is per thread
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

} // namespace

size_t TexCache::auto_budget() {
    uint64_t ram = 0;
#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) ram = ms.ullTotalPhys;
#else
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page > 0) ram = static_cast<uint64_t>(pages) * static_cast<uint64_t>(page);
#endif
    uint64_t b = ram / 4; // a quarter of the RAM (Steam Deck 16 GiB: 4 GiB)
    b = std::max<uint64_t>(b, uint64_t{256} << 20);
    if (sizeof(size_t) < 8) b = std::min<uint64_t>(b, uint64_t{1} << 30); // 32-bit builds
    return static_cast<size_t>(b);
}

int TexCache::auto_workers() {
    int hw = static_cast<int>(std::thread::hardware_concurrency());
    return std::clamp(hw / 2 - 2, 1, 4); // 12 threads: 4, Steam Deck (8): 2
}

// DEC-132: up to (host threads - 4, at most 8) decoding at once while the
// game waits: 12 threads: 4 more, Steam Deck (8): 2 more
int TexCache::auto_extra(int workers) {
    int hw = static_cast<int>(std::thread::hardware_concurrency());
    return std::max(0, std::min(8, hw - 4) - workers);
}

TexCache::TexCache(Ps2TexPack* pack, size_t budget, int workers, bool preload, const std::vector<uint64_t>* first, int extra)
    : pack_(pack), budget_(budget ? budget : auto_budget()) {
    if (preload) {
        // DEC-132: the usage list's names first (in the pack, once), then
        // the pack's own order
        const uint32_t n = ps2_texpack_count(pack);
        order_.reserve(n);
        if (first)
            for (uint64_t nm : *first)
                if (ps2_texpack_has(pack, nm) && listed_.insert(nm).second) order_.push_back(nm);
        for (uint32_t i = 0; i < n; ++i) {
            uint64_t nm = ps2_texpack_name(pack, i);
            if (!listed_.count(nm)) order_.push_back(nm);
        }
    }
    preload_n_ = static_cast<uint32_t>(order_.size());
    st_.preload_total = preload_n_;
    if (workers <= 0) workers = auto_workers();
    extra_max_ = extra < 0 ? auto_extra(workers) : extra;
    for (int i = 0; i < workers; ++i) threads_.emplace_back([this] { run(); });
}

TexCache::~TexCache() {
    {
        std::lock_guard<std::mutex> lk(m_);
        stop_ = true;
    }
    cv_.notify_all();
    hold_cv_.notify_all();
    for (auto& t : threads_) t.join();
    for (auto& e : extras_) // (stop_: each one returns; none is added any more)
        if (e.t.joinable()) e.t.join();
}

TexCache::State TexCache::get(uint64_t name, std::shared_ptr<const Tex>* out) {
    std::lock_guard<std::mutex> lk(m_);
    Slot& s = slots_[name];
    if (!s.asked) { // DEC-132: the usage list
        s.asked = true;
        if (asked_.size() < (size_t{1} << 20)) asked_.push_back(name);
    }
    if (s.tex) {
        s.used = ++stamp_;
        s.preloaded_unused = false;
        *out = s.tex;
        return READY;
    }
    if (s.bad) return NONE;
    ++st_.waits;
    if (s.busy) {
        // being decoded by the preload: kept even over the budget (else
        // dropped, and asked again only at the next look)
        // FR : demandée pendant son préchargement : gardée comme une demande
        s.wanted = true;
    } else if (!s.queued) {
        s.queued = true;
        demand_.push_back(name);
        cv_.notify_one();
        st_.demand_peak = std::max<uint64_t>(st_.demand_peak, demand_.size() + static_cast<size_t>(running_));
        // DEC-133: more asked for (and being decoded) than workers: one
        // more for the game. Counted with what is queued, not only what
        // runs: a burst of requests is queued before idle workers wake up.
        // FR : plus de demandes que de fils : un fil de plus pendant que le jeu attend
        if (extra_live_ < extra_max_ &&
            static_cast<int>(demand_.size()) + running_ > static_cast<int>(threads_.size()) + extra_live_) {
            for (auto it = extras_.begin(); it != extras_.end();) { // the ones gone (returned: joined at once)
                if (it->done) {
                    it->t.join();
                    it = extras_.erase(it);
                } else {
                    ++it;
                }
            }
            extras_.emplace_back();
            Extra* e = &extras_.back();
            ++extra_live_;
            ++st_.extra_started;
            e->t = std::thread([this, e] { run_extra(e); });
        }
    }
    return PENDING;
}

bool TexCache::next_demand(uint64_t* name) {
    while (!demand_.empty()) {
        uint64_t n = demand_.front();
        demand_.pop_front();
        Slot& s = slots_[n];
        s.queued = false;
        if (s.tex || s.bad || s.busy) continue;
        s.busy = true;
        *name = n;
        return true;
    }
    return false;
}

bool TexCache::next_job(uint64_t* name, bool* demand) {
    if (next_demand(name)) {
        *demand = true;
        return true;
    }
    while (preload_next_ < preload_n_ && !st_.preload_full) {
        if (st_.bytes >= budget_) { st_.preload_full = true; break; }
        uint64_t n = order_[preload_next_++];
        Slot& s = slots_[n];
        if (s.tex || s.bad || s.busy) continue;
        s.busy = true;
        *name = n;
        *demand = false;
        return true;
    }
    return false;
}

void TexCache::evict_for(size_t bytes, uint64_t keep) {
    while (st_.bytes + bytes > budget_) {
        Slot* old = nullptr;
        for (auto& [n, s] : slots_)
            if (s.tex && n != keep && (!old || s.used < old->used)) old = &s;
        if (!old) return; // alone over the budget: kept anyway
        st_.bytes -= mip_texels(old->tex->w, old->tex->h, old->tex->levels) * 4u;
        old->tex.reset(); // a get() that took it keeps its copy
        ++st_.evicted;
    }
}

void TexCache::finish(uint64_t name, bool demand, Tex* t) {
    Slot& s = slots_[name];
    s.busy = false;
    if (s.wanted) demand = true;
    s.wanted = false;
    if (!t) {
        s.bad = true;
        ++st_.failed;
    } else {
        size_t bytes = mip_texels(t->w, t->h, t->levels) * 4u;
        if (!demand && st_.bytes + bytes > budget_) {
            st_.preload_full = true; // the rest is decoded when the game draws it
            delete t; // asked meanwhile: get() asks again when ready_gen() changes
        } else {
            if (demand) evict_for(bytes, name);
            s.tex.reset(t);
            s.bytes = bytes;
            // DEC-132: a listed texture preloaded and not drawn yet goes
            // after the other preloaded ones when making room
            if (!demand && !s.used && listed_.count(name)) s.used = 1;
            st_.bytes += bytes;
            if (demand) {
                ++st_.on_demand;
            } else {
                ++st_.preloaded;
                s.preloaded_unused = true;
            }
        }
    }
    gen_.fetch_add(1, std::memory_order_release);
}

// one texture decoded, the lock released meanwhile
void TexCache::decode(uint64_t name, bool demand, bool extra, std::unique_lock<std::mutex>& lk) {
    ++running_;
    if (hold_) hold_cv_.wait(lk, [this] { return !hold_ || stop_; });
    lk.unlock();
    auto* t = new Tex;
    t->px = ps2_texpack_load(pack_, name, &t->w, &t->h);
    t->px = mip_chain(t->px, t->w, t->h, &t->levels); // ISSUE-120: here, not on the renderer's thread
    if (!t->px) { delete t; t = nullptr; }
    lk.lock();
    if (extra && t) ++st_.extra_decoded;
    finish(name, demand, t);
    --running_;
    idle_cv_.notify_all();
}

void TexCache::run() {
    lower_priority();
    std::unique_lock<std::mutex> lk(m_);
    for (;;) {
        uint64_t name = 0;
        bool demand = false;
        while (!stop_ && !next_job(&name, &demand)) {
            idle_cv_.notify_all();
            cv_.wait(lk);
        }
        if (stop_) return;
        decode(name, demand, false, lk);
    }
}

// DEC-132: an extra worker: only what the game asks for; returns after 1 s
// without any
void TexCache::run_extra(Extra* me) {
    lower_priority();
    std::unique_lock<std::mutex> lk(m_);
    while (!stop_) {
        uint64_t name = 0;
        if (next_demand(&name)) {
            decode(name, true, true, lk);
            continue;
        }
        idle_cv_.notify_all();
        if (cv_.wait_for(lk, std::chrono::seconds(1)) == std::cv_status::timeout && demand_.empty()) break;
    }
    --extra_live_;
    me->done = true;
}

void TexCache::hold_decoding(bool on) {
    {
        std::lock_guard<std::mutex> lk(m_);
        hold_ = on;
    }
    hold_cv_.notify_all();
}

void TexCache::wait() {
    std::unique_lock<std::mutex> lk(m_);
    idle_cv_.wait(lk, [this] {
        bool preload_done = preload_next_ >= preload_n_ || st_.preload_full;
        bool demand_done = true;
        for (uint64_t n : demand_) {
            const Slot& s = slots_[n];
            if (!s.tex && !s.bad) demand_done = false;
        }
        return stop_ || (running_ == 0 && demand_done && preload_done);
    });
}

TexCache::Stats TexCache::stats() {
    std::lock_guard<std::mutex> lk(m_);
    Stats s = st_;
    s.preload_left = preload_n_ - preload_next_;
    s.extra_live = extra_live_;
    s.running = running_;
    return s;
}

std::vector<TexUsage> TexCache::usage() {
    std::lock_guard<std::mutex> lk(m_);
    std::vector<TexUsage> out;
    out.reserve(asked_.size());
    for (uint64_t n : asked_) {
        const Slot& s = slots_[n];
        if (!s.bad) out.push_back({n, s.bytes});
    }
    return out;
}

// ---- DEC-132: usage list file ----------------------------------------------
// "ps2-texture-usage 1", then one line per texture: 16 hex digits of its
// name, a space, its decoded bytes in decimal.

namespace {
constexpr char kUsageHead[] = "ps2-texture-usage 1\n";
constexpr size_t kUsageLine = 16 + 1 + 20 + 1; // longest line

bool replace_file(const char* src, const char* dst) {
#ifdef _WIN32
    return MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(src, dst) == 0;
#endif
}
} // namespace

bool texusage_read(const char* path, size_t max_entries, std::vector<TexUsage>* out) {
    out->clear();
    if (!path || !*path) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const size_t max = sizeof kUsageHead + max_entries * kUsageLine;
    std::vector<char> t;
    long sz = -1;
    bool ok = std::fseek(f, 0, SEEK_END) == 0 && (sz = std::ftell(f)) >= 0 && static_cast<size_t>(sz) <= max && std::fseek(f, 0, SEEK_SET) == 0;
    if (ok) {
        t.resize(static_cast<size_t>(sz));
        ok = std::fread(t.data(), 1, t.size(), f) == t.size();
    }
    std::fclose(f);
    const size_t hl = sizeof kUsageHead - 1;
    if (!ok || t.size() < hl || std::memcmp(t.data(), kUsageHead, hl) != 0) return false;
    std::unordered_set<uint64_t> seen;
    size_t i = hl;
    while (i < t.size()) {
        uint64_t name = 0, bytes = 0;
        size_t k = 0;
        for (; k < 16 && i + k < t.size(); ++k) {
            const char c = t[i + k];
            const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (v < 0) break;
            name = name << 4 | static_cast<uint64_t>(v);
        }
        if (k != 16 || i + 16 >= t.size() || t[i + 16] != ' ') { out->clear(); return false; }
        i += 17;
        size_t d = 0;
        for (; i < t.size() && t[i] >= '0' && t[i] <= '9' && d < 19; ++i, ++d) bytes = bytes * 10u + static_cast<uint64_t>(t[i] - '0');
        if (d == 0 || i >= t.size() || t[i] != '\n' || !seen.insert(name).second || out->size() >= max_entries) {
            out->clear();
            return false;
        }
        ++i;
        out->push_back({name, bytes});
    }
    return true;
}

bool texusage_write(const char* path, const std::vector<TexUsage>& list) {
    if (!path || !*path) return false;
    const std::string tmp = std::string(path) + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fputs(kUsageHead, f) >= 0;
    for (const TexUsage& u : list)
        ok = ok && std::fprintf(f, "%016llx %llu\n", static_cast<unsigned long long>(u.name),
                                static_cast<unsigned long long>(std::min<uint64_t>(u.bytes, 9999999999999999999ull))) > 0;
    ok = std::fflush(f) == 0 && ok;
    ok = std::fclose(f) == 0 && ok;
    if (ok) ok = replace_file(tmp.c_str(), path);
    if (!ok) std::remove(tmp.c_str());
    return ok;
}

std::vector<TexUsage> texusage_merge(const std::vector<TexUsage>& old, const std::vector<TexUsage>& now, size_t max_entries) {
    std::vector<TexUsage> out(old.begin(), old.begin() + static_cast<std::ptrdiff_t>(std::min(old.size(), max_entries)));
    std::unordered_map<uint64_t, size_t> at;
    for (size_t i = 0; i < out.size(); ++i) at.emplace(out[i].name, i);
    for (const TexUsage& u : now) {
        auto it = at.find(u.name);
        if (it != at.end()) {
            if (u.bytes) out[it->second].bytes = u.bytes;
        } else if (out.size() < max_entries) {
            at.emplace(u.name, out.size());
            out.push_back(u);
        }
    }
    return out;
}

size_t texusage_budget(uint64_t list_bytes) {
    const uint64_t want = list_bytes + list_bytes / 2u + (uint64_t{512} << 20);
    const uint64_t lo = uint64_t{1} << 30, hi = TexCache::auto_budget();
    return static_cast<size_t>(std::min<uint64_t>(std::max<uint64_t>(want, lo), std::max<uint64_t>(hi, uint64_t{256} << 20)));
}

} // namespace ps2gpu
