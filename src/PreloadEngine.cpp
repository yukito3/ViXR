#include "PreloadEngine.h"
#include "ImageDecoder.h"

#include <algorithm>

PreloadEngine::~PreloadEngine() {
    Stop();
}

void PreloadEngine::Start(HWND notifyWnd, size_t maxBytes) {
    Stop();
    notifyWnd_ = notifyWnd;
    maxBytes_ = std::max<size_t>(64ULL * 1024 * 1024, maxBytes);
    stop_.store(false);
    notifyPosted_.store(false);

    const unsigned int hw = std::thread::hardware_concurrency();
    const unsigned int count = std::clamp(hw ? hw / 2u : 3u, 3u, 5u);
    // 常に最低 1 スレッドを現在表示画像（priority==0）専用ファストレーンとして空けておく
    maxPrefetchWorkers_ = static_cast<int>(count) - 1;
    prefetchActive_ = 0;
    workers_.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
        workers_.emplace_back(&PreloadEngine::WorkerLoop, this);
    }
}

void PreloadEngine::Stop() {
    stop_.store(true);
    queueCv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    Clear();
}

void PreloadEngine::Clear() {
    // ロック順序を常に queueMutex_ -> cacheMutex_ で統一してデッドロックを防止
    std::lock_guard qlock(queueMutex_);
    std::lock_guard clock(cacheMutex_);
    queue_.clear();
    inFlight_.clear();
    cache_.clear();
    lru_.clear();
    cacheBytes_ = 0;
}

void PreloadEngine::Invalidate(uint64_t cacheKey) {
    std::lock_guard lock(cacheMutex_);
    auto it = cache_.find(cacheKey);
    if (it != cache_.end()) {
        cacheBytes_ -= it->second.bytes;
        lru_.erase(it->second.lruIt);
        cache_.erase(it);
    }
}

DecodedImagePtr PreloadEngine::Get(uint64_t cacheKey) {
    std::lock_guard lock(cacheMutex_);
    auto it = cache_.find(cacheKey);
    if (it == cache_.end()) return nullptr;
    lru_.splice(lru_.begin(), lru_, it->second.lruIt);
    return it->second.img;
}

bool PreloadEngine::IsTracked(uint64_t cacheKey) {
    std::lock_guard qlock(queueMutex_);
    std::lock_guard clock(cacheMutex_);
    if (cache_.find(cacheKey) != cache_.end()) return true;
    if (inFlight_.count(cacheKey)) return true;
    for (const auto& j : queue_) {
        if (j.cacheKey == cacheKey) return true;
    }
    return false;
}

int PreloadEngine::ActiveDecodeCount() {
    std::lock_guard qlock(queueMutex_);
    return static_cast<int>(inFlight_.size());
}

int PreloadEngine::QueuedCount() {
    std::lock_guard qlock(queueMutex_);
    return static_cast<int>(queue_.size());
}

void PreloadEngine::CancelQueued(uint64_t generation, uint64_t currentKey) {
    generation_.store(generation);
    currentKey_.store(currentKey);
    std::lock_guard qlock(queueMutex_);
    queue_.clear();
}

void PreloadEngine::UpdateTargets(uint64_t generation, const std::vector<PreloadTarget>& targets) {
    generation_.store(generation);
    if (!targets.empty()) currentKey_.store(targets[0].cacheKey);

    {
        // queueMutex_ と cacheMutex_ を同時に確保し、inFlight_ と cache_ の間の取りこぼしレースを根絶する
        std::lock_guard qlock(queueMutex_);
        std::lock_guard clock(cacheMutex_);

        queue_.clear();
        for (const auto& t : targets) {
            auto cit = cache_.find(t.cacheKey);
            if (cit != cache_.end()) {
                lru_.splice(lru_.begin(), lru_, cit->second.lruIt);
                continue;
            }
            if (inFlight_.count(t.cacheKey)) {
                // すでにデコード中：完了時に必ず cache_ へ入り、currentKey_ 一致なら通知される
                continue;
            }
            queue_.push_back(Job{generation, t.cacheKey, t.path, t.priority});
        }
    }
    queueCv_.notify_all();
}

void PreloadEngine::PutLocked(uint64_t key, DecodedImagePtr img) {
    const size_t bytes = img ? img->memoryBytes() : 0;
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        cacheBytes_ -= it->second.bytes;
        it->second.img = std::move(img);
        it->second.bytes = bytes;
        cacheBytes_ += bytes;
        lru_.splice(lru_.begin(), lru_, it->second.lruIt);
    } else {
        lru_.push_front(key);
        cache_[key] = CacheItem{std::move(img), bytes, lru_.begin()};
        cacheBytes_ += bytes;
    }

    const uint64_t protectedKey = currentKey_.load();
    while ((cacheBytes_ > maxBytes_ || cache_.size() > maxCount_) && cache_.size() > 1) {
        uint64_t victim = lru_.back();
        if (victim == protectedKey) {
            if (lru_.size() <= 1) break;
            auto prev = std::prev(lru_.end(), 2);
            victim = *prev;
            lru_.erase(prev);
        } else {
            lru_.pop_back();
        }
        auto vit = cache_.find(victim);
        if (vit != cache_.end()) {
            cacheBytes_ -= vit->second.bytes;
            cache_.erase(vit);
        }
    }
}

void PreloadEngine::WorkerLoop() {
    WicThreadContext wic;
    for (;;) {
        Job job;
        bool countedPrefetch = false;
        {
            std::unique_lock lock(queueMutex_);
            auto pickBest = [&]() -> int {
                int bestIdx = -1;
                for (int i = 0; i < static_cast<int>(queue_.size()); ++i) {
                    const Job& j = queue_[i];
                    // 先読みジョブは専用ファストレーン（1スレッド）を残して実行
                    if (j.priority > 0 && prefetchActive_ >= maxPrefetchWorkers_) continue;
                    if (bestIdx < 0 || j.priority < queue_[bestIdx].priority) bestIdx = i;
                }
                return bestIdx;
            };

            queueCv_.wait(lock, [&] { return stop_.load() || pickBest() >= 0; });
            if (stop_.load()) break;

            const int idx = pickBest();
            if (idx < 0) continue;
            job = std::move(queue_[idx]);
            queue_.erase(queue_.begin() + idx);

            if (!inFlight_.insert(job.cacheKey).second) continue;
            if (job.priority > 0) {
                ++prefetchActive_;
                countedPrefetch = true;
            }
        }

        // 一度 inFlight_ に入れたジョブは世代が進んでも必ず完遂して cache_ へ格納する
        DecodedImagePtr img = ImageDecoder::DecodeFullImage(wic.factory(), job.path, 8192);

        bool isCurrent = false;
        bool hasMore = false;
        {
            std::lock_guard qlock(queueMutex_);
            std::lock_guard clock(cacheMutex_);
            PutLocked(job.cacheKey, img);
            inFlight_.erase(job.cacheKey);
            if (countedPrefetch) --prefetchActive_;
            isCurrent = (job.cacheKey == currentKey_.load());
            hasMore = !queue_.empty();
        }
        if (hasMore) queueCv_.notify_one();

        // 現在表示中の画像であれば世代に関わらず必ず UI スレッドへ通知する
        if (isCurrent || (job.generation == generation_.load() && !notifyPosted_.exchange(true))) {
            if (notifyWnd_) PostMessageW(notifyWnd_, WM_APP_IMAGE_READY, 0, 0);
        }
    }
}
