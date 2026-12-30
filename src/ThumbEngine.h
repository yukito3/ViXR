#pragma once

#include "Common.h"
#include "TempCache.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

struct ThumbReadyItem {
    uint64_t         generation = 0;
    uint64_t         cacheKey = 0;
    int              entryIndex = -1;
    int              origWidth = 0;
    int              origHeight = 0;
    bool             failed = false;
};

// サムネイル非同期生成エンジン（マルチスレッド + 優先度キュー + 一時キャッシュ連携）
class ThumbEngine {
public:
    ThumbEngine() = default;
    ~ThumbEngine();

    void Start(HWND notifyWnd, TempThumbCache* cache);
    void Stop();

    // 世代を進めて古い未処理リクエストを一括キャンセル
    void SetGeneration(uint64_t generation);

    // ビューア表示中はサムネイル生成を一時停止してディスク/CPU をビューアへ譲る
    void SetPaused(bool paused);

    // サムネイル生成を要求（すでにキャッシュにある場合は即 true を返し bmp を設定）
    bool RequestOrGet(uint64_t generation, int entryIndex, uint64_t cacheKey,
                      const std::wstring& path, int priority, DecodedBitmapPtr& outCached);

    // UI スレッドで完了通知を取り出す
    void DrainCompleted(std::vector<ThumbReadyItem>& out);

    // 生成サムネイルの基準最大辺（拡大しても再デコード不要にするため 360px 統一）
    static constexpr int kDecodeMaxDim = 360;

private:
    struct Job {
        uint64_t     generation = 0;
        int          entryIndex = -1;
        uint64_t     cacheKey = 0;
        std::wstring path;
        int          priority = 0; // 小さいほど優先
    };

    void WorkerLoop();

    HWND            notifyWnd_ = nullptr;
    TempThumbCache* cache_ = nullptr;

    std::atomic<bool>     stop_{false};
    std::atomic<bool>     paused_{false};
    std::atomic<uint64_t> generation_{0};
    std::atomic<bool>     notifyPosted_{false};

    std::mutex                   queueMutex_;
    std::condition_variable      queueCv_;
    std::vector<Job>             queue_;
    std::unordered_set<uint64_t> inFlight_;

    std::mutex                  doneMutex_;
    std::vector<ThumbReadyItem> done_;

    std::vector<std::thread> workers_;
};
