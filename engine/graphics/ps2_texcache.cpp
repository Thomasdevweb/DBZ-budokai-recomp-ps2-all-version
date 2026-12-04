// FR : Cache des textures d'un pack : décodage sur des fils à part, préchargement (ISSUE-120).
// See ps2_texcache.hpp.
#include "graphics/ps2_texcache.hpp"

#include <algorithm>
#include <cstdlib>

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

TexCache::TexCache(Ps2TexPack* pack, size_t budget, int workers, bool preload)
    : pack_(pack), budget_(budget ? budget : auto_budget()) {
    preload_n_ = preload ? ps2_texpack_count(pack) : 0;
    st_.preload_total = preload_n_;
    if (workers <= 0) workers = auto_workers();
    for (int i = 0; i < workers; ++i) threads_.emplace_back([this] { run(); });
}

TexCache::~TexCache() {
    {
        std::lock_guard<std::mutex> lk(m_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
}

TexCache::State TexCache::get(uint64_t name, std::shared_ptr<const Tex>* out) {
    std::lock_guard<std::mutex> lk(m_);
    Slot& s = slots_[name];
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
    }
    return PENDING;
}

bool TexCache::next_job(uint64_t* name, bool* demand) {
    while (!demand_.empty()) {
        uint64_t n = demand_.front();
        demand_.pop_front();
        Slot& s = slots_[n];
        s.queued = false;
        if (s.tex || s.bad || s.busy) continue;
        s.busy = true;
        *name = n;
        *demand = true;
        return true;
    }
    while (preload_next_ < preload_n_ && !st_.preload_full) {
        if (st_.bytes >= budget_) { st_.preload_full = true; break; }
        uint64_t n = ps2_texpack_name(pack_, preload_next_++);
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

void TexCache::run() {
    lower_priority();
    for (;;) {
        uint64_t name = 0;
        bool demand = false;
        {
            std::unique_lock<std::mutex> lk(m_);
            while (!stop_ && !next_job(&name, &demand)) {
                idle_cv_.notify_all();
                cv_.wait(lk);
            }
            if (stop_) return;
            ++running_;
        }
        auto* t = new Tex;
        t->px = ps2_texpack_load(pack_, name, &t->w, &t->h);
        t->px = mip_chain(t->px, t->w, t->h, &t->levels); // ISSUE-120: here, not on the renderer's thread
        if (!t->px) { delete t; t = nullptr; }
        {
            std::lock_guard<std::mutex> lk(m_);
            finish(name, demand, t);
            --running_;
        }
        idle_cv_.notify_all();
    }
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
    return s;
}

} // namespace ps2gpu
