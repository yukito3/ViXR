#pragma once

#include "Common.h"

#include <atomic>
#include <condition_variable>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct PreloadTarget {
    uint64_t     cacheKey = 0;
    std::wstring path;
    int          priority = 0; // 小さいほど高優先（0=現在表示画像）
};

// スライドショー・ビューア用 先読み（プリフェッチ）デコードエンジン
// 現在画像、前後画像、および ±jumpStep のジャンプ先をバックグラウンドで優先度付き先読みする
class PreloadEngine {
public:
    PreloadEngine() = default;
    ~PreloadEngine();

    void Start(HWND notifyWnd, size_t maxBytes = 384ULL * 1024 * 1024);
    void Stop();

    // プリフェッチ対象リストを更新（古いウィンドウ外の未着手ジョブを破棄）
    void UpdateTargets(uint64_t generation, const std::vector<PreloadTarget>& targets);

    // 未着手の待機キューだけ即クリア（キーリピート中の無駄な先読み抑止）
    void CancelQueued(uint64_t generation, uint64_t currentKey);

    // キャッシュから即取得（未完了なら nullptr）
    DecodedImagePtr Get(uint64_t cacheKey);

    // キャッシュ済み・デコード中・キュー待ちのいずれかにあるか
    bool IsTracked(uint64_t cacheKey);

    // 現在デコード実行中のワーカー数 / キュー待機数
    int ActiveDecodeCount();
    int QueuedCount();

    // 特定キーを削除（ファイル削除・リネーム時）
    void Invalidate(uint64_t cacheKey);
    void Clear();
    void ConsumeNotify() { notifyPosted_.store(false); }

private:
    struct CacheItem {
        DecodedImagePtr               img;
        size_t                        bytes = 0;
        std::list<uint64_t>::iterator lruIt;
    };

    struct Job {
        uint64_t     generation = 0;
        uint64_t     cacheKey = 0;
        std::wstring path;
        int          priority = 0;
    };

    void WorkerLoop();
    void PutLocked(uint64_t key, DecodedImagePtr img);

    HWND   notifyWnd_ = nullptr;
    size_t maxBytes_ = 384ULL * 1024 * 1024;
    size_t maxCount_ = 14;
    int    maxPrefetchWorkers_ = 1;
    int    prefetchActive_ = 0;

    std::atomic<bool>     stop_{false};
    std::atomic<uint64_t> generation_{0};
    std::atomic<uint64_t> currentKey_{0};
    std::atomic<bool>     notifyPosted_{false};

    std::mutex                             cacheMutex_;
    std::list<uint64_t>                    lru_;
    std::unordered_map<uint64_t, CacheItem> cache_;
    size_t                                 cacheBytes_ = 0;

    std::mutex                   queueMutex_;
    std::condition_variable      queueCv_;
    std::vector<Job>             queue_;
    std::unordered_set<uint64_t> inFlight_;

    std::vector<std::thread> workers_;
};
