#include "ThumbEngine.h"
#include "ImageDecoder.h"

#include <algorithm>

ThumbEngine::~ThumbEngine() {
    Stop();
}

void ThumbEngine::Start(HWND notifyWnd, TempThumbCache* cache) {
    Stop();
    notifyWnd_ = notifyWnd;
    cache_ = cache;
    stop_.store(false);
    notifyPosted_.store(false);

    const unsigned int hw = std::thread::hardware_concurrency();
    const unsigned int count = std::clamp(hw ? hw : 4u, 2u, 6u);
    workers_.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
        workers_.emplace_back(&ThumbEngine::WorkerLoop, this);
    }
}

void ThumbEngine::Stop() {
    stop_.store(true);
    queueCv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    {
        std::lock_guard lock(queueMutex_);
        queue_.clear();
        inFlight_.clear();
    }
    {
        std::lock_guard lock(doneMutex_);
        done_.clear();
    }
}

void ThumbEngine::SetGeneration(uint64_t generation) {
    generation_.store(generation);
    std::lock_guard lock(queueMutex_);
    queue_.clear();
    inFlight_.clear();
}

void ThumbEngine::SetPaused(bool paused) {
    {
        std::lock_guard lock(queueMutex_);
        paused_.store(paused);
    }
    if (!paused) queueCv_.notify_all();
}

bool ThumbEngine::RequestOrGet(uint64_t generation, int entryIndex, uint64_t cacheKey,
                               const std::wstring& path, int priority, DecodedBitmapPtr& outCached) {
    if (cache_) {
        if (auto bmp = cache_->Get(cacheKey)) {
            outCached = std::move(bmp);
            return true;
        }
    }

    std::lock_guard lock(queueMutex_);
    if (generation != generation_.load()) return false;
    if (!inFlight_.insert(cacheKey).second) {
        // すでにキュー中なら優先度だけ引き上げる
        for (auto& j : queue_) {
            if (j.cacheKey == cacheKey) {
                j.priority = std::min(j.priority, priority);
                break;
            }
        }
        return false;
    }
    queue_.push_back(Job{generation, entryIndex, cacheKey, path, priority});
    queueCv_.notify_one();
    return false;
}

void ThumbEngine::DrainCompleted(std::vector<ThumbReadyItem>& out) {
    notifyPosted_.store(false);
    std::lock_guard lock(doneMutex_);
    out.swap(done_);
    done_.clear();
}

void ThumbEngine::WorkerLoop() {
    WicThreadContext wic;
    for (;;) {
        Job job;
        {
            std::unique_lock lock(queueMutex_);
            queueCv_.wait(lock, [&] { return stop_.load() || (!paused_.load() && !queue_.empty()); });
            if (stop_.load()) break;

            // 最も priority の小さいジョブを取り出す
            auto bestIt = queue_.begin();
            for (auto it = queue_.begin() + 1; it != queue_.end(); ++it) {
                if (it->priority < bestIt->priority) bestIt = it;
            }
            job = std::move(*bestIt);
            queue_.erase(bestIt);
        }

        if (job.generation != generation_.load()) {
            std::lock_guard lock(queueMutex_);
            inFlight_.erase(job.cacheKey);
            continue;
        }

        DecodedBitmapPtr bmp;
        int origW = 0, origH = 0;
        if (cache_) bmp = cache_->Get(job.cacheKey);
        if (!bmp) {
            bmp = ImageDecoder::DecodeThumbnail(wic.factory(), job.path, kDecodeMaxDim, origW, origH);
            if (bmp && cache_) {
                cache_->Put(job.cacheKey, bmp);
            }
        }

        {
            std::lock_guard lock(queueMutex_);
            inFlight_.erase(job.cacheKey);
        }

        if (job.generation != generation_.load()) continue;

        {
            std::lock_guard lock(doneMutex_);
            done_.push_back(ThumbReadyItem{
                job.generation,
                job.cacheKey,
                job.entryIndex,
                origW,
                origH,
                bmp == nullptr
            });
        }

        if (!notifyPosted_.exchange(true) && notifyWnd_) {
            PostMessageW(notifyWnd_, WM_APP_THUMB_READY, 0, 0);
        }
    }
}
